#pragma once
#include "Core/Base.h"
#include "RHI/Core/Buffer.h"
#include "RHI/Core/DescriptorSet.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "RHI/Render.h"
#include "RHI/RenderDefines.h"
#include "Render3D/Common/FrameResourceSubmission.h"
#include <format>
#include <functional>
#include <vector>

namespace ya
{

/**
 * @brief Per-material parameter storage: one UBO arena, one parameter descriptor set.
 *
 * Parameters live at slotSize-strided slots of a single buffer, and the one param DS
 * declares binding 0 as a dynamic uniform buffer whose range is slotSize. A draw
 * addresses its material by passing paramOffset(i) as the bind dynamic offset, so
 * N materials need one DS instead of N -- the descriptor set count stops growing with
 * the material count.
 *
 * Resource DSs stay one per material: the resources live in their own bindings, which a
 * dynamic offset cannot address.
 *
 * Grows by 2x when ensureCapacity() is called with more materials than the current cap.
 *
 * @tparam TMaterial  Material type (must expose getIndex(), getParamVersion(), getResourceVersion(), isParamDirty/setParamDirty, isResourceDirty/setResourceDirty)
 * @tparam TParamUBO  UBO struct stored per material
 */
/// The capacity decision a caller makes in prepare and then obeys in execute. A pool that
/// cannot hold every material index refuses by name; it never clamps and lets the caller
/// index past its end.
struct FPoolCapacityDecision
{
    uint32_t capacity = 0;  ///< Capacity in effect after the decision.
    uint32_t required = 0;  ///< What the caller asked for.
    bool     bGrow    = false;  ///< The pool grew: every material has to be re-uploaded.
    bool     bRefused = false;  ///< required > cap: the caller must not bind this pool.
};

/// The doubling rule on its own, so the decision can be tested without a device: grow to the
/// next power of two, and refuse (leaving the capacity untouched) when the request exceeds
/// the cap. The refusal check comes first on purpose: it is what keeps `next *= 2` away from the
/// uint32 wraparound, so any future cap has to stay well below 2^31.
[[nodiscard]] inline FPoolCapacityDecision planPoolCapacity(uint32_t current, uint32_t required, uint32_t maxCap)
{
    FPoolCapacityDecision decision{.capacity = current, .required = required};
    if (required <= current) {
        return decision;
    }
    if (required > maxCap) {
        decision.bRefused = true;
        return decision;
    }
    uint32_t next = std::max<uint32_t>(1, current);
    while (next < required) {
        next *= 2;
    }
    decision.capacity = std::min(next, maxCap);
    decision.bGrow    = true;
    return decision;
}

template <typename TMaterial, typename TParamUBO>
struct MaterialDescPool
{
    static constexpr uint32_t MAX_CAP = 2048;

    IRender*                     _render = nullptr;
    stdptr<IDescriptorSetLayout> _paramDSL;
    stdptr<IDescriptorSetLayout> _resourceDSL;
    // Returns pool sizes for N materials (called during rebuild)
    std::function<std::vector<DescriptorPoolSize>(uint32_t)> _poolSizeFn;

    stdptr<IDescriptorPool>          _pool;
    /// The one parameter buffer: capacity slots of slotSize bytes each.
    stdptr<IBuffer>                  _paramArena;
    /// One parameter DS for the whole pool; binding 0 is a dynamic uniform buffer.
    DescriptorSetHandle              _paramDS;
    std::vector<DescriptorSetHandle> _resourceDSs;
    /// Bytes between consecutive materials in the arena: the UBO struct rounded up to
    /// the backend uniform-buffer offset alignment.
    uint32_t                         _slotSize = 0;
    std::vector<uint64_t>            _uploadedParamVersions;
    std::vector<uint64_t>            _uploadedResourceVersions;
    uint32_t                         _capacity = 0;
    // The last refusal this frame path printed, so an unchanged overflow does not print every frame.
    uint32_t                         _refusedMaterialCount = 0;

    void init(IRender*                                                 render,
              stdptr<IDescriptorSetLayout>                             paramDSL,
              stdptr<IDescriptorSetLayout>                             resourceDSL,
              std::function<std::vector<DescriptorPoolSize>(uint32_t)> poolSizeFn,
              uint32_t                                                 initialCapacity = 16)
    {
        _render      = render;
        _paramDSL    = std::move(paramDSL);
        _resourceDSL = std::move(resourceDSL);
        _poolSizeFn  = std::move(poolSizeFn);
        rebuild(initialCapacity);
    }

    /// Decides the capacity for this frame. The answer has to be obeyed by the caller: with
    /// `bRefused` set, no descriptor set of this pool may be bound, because the indices that
    /// did not fit are exactly the ones that would read past the end.
    FPoolCapacityDecision ensureCapacity(uint32_t materialCount)
    {
        const FPoolCapacityDecision decision = planPoolCapacity(_capacity, materialCount, MAX_CAP);
        if (decision.bRefused) {
            // This runs from the draw path: one line per distinct overflow, not one per frame.
            if (materialCount != _refusedMaterialCount) {
                _refusedMaterialCount = materialCount;
                YA_CORE_ERROR("material pool refuses {} materials, above its cap of {}", materialCount, MAX_CAP);
            }
            return decision;
        }
        _refusedMaterialCount = 0;
        if (decision.bGrow) {
            rebuild(decision.capacity);
        }
        return decision;
    }

    [[nodiscard]] bool owns(uint32_t index) const { return index < _capacity; }
    [[nodiscard]] uint32_t capacity() const { return _capacity; }

    /// The one parameter DS. Every material binds the same set and picks its slot with
    /// paramOffset(); an index argument would suggest N sets again.
    [[nodiscard]] DescriptorSetHandle paramDS() const { return _paramDS; }
    DescriptorSetHandle               resourceDS(uint32_t i) const { return checkedSlot(i, _resourceDSs, "resource"); }
    /// The dynamic uniform-buffer offset that addresses material i parameters.
    [[nodiscard]] uint32_t paramOffset(uint32_t i) const { return i * _slotSize; }
    [[nodiscard]] uint32_t slotSize() const { return _slotSize; }
    IBuffer*               paramArena() const { return _paramArena.get(); }

    /**
     * @brief Flush upload state for one material for this consumer.
     * @param forceUpdate  True when the pool was just rebuilt and all materials need a full update.
     * @param onParam      void(IBuffer* arena, uint32_t offset, TMaterial* mat) — write the
     *                     material UBO bytes into its arena slot
     * @param onResource   void(DescriptorSetHandle ds, TMaterial* mat) — write texture DS
     */
    template <typename FOnParam, typename FOnResource>
    bool flushDirty(TMaterial* mat, bool forceUpdate, FOnParam onParam, FOnResource onResource)
    {
        uint32_t idx             = static_cast<uint32_t>(mat->getIndex());
        if (!owns(idx)) {
            // The pool refused this material's index; touching it here would be the read past
            // the end the refresh decision exists to prevent.
            return false;
        }
        uint64_t paramVersion    = mat->getParamVersion();
        uint64_t resourceVersion = mat->getResourceVersion();

        if (forceUpdate || _uploadedParamVersions[idx] != paramVersion) {
            onParam(_paramArena.get(), paramOffset(idx), mat);
            _uploadedParamVersions[idx] = paramVersion;
            mat->setParamDirty(false);
        }
        if (forceUpdate || _uploadedResourceVersions[idx] != resourceVersion) {
            onResource(_resourceDSs[idx], mat);
            _uploadedResourceVersions[idx] = resourceVersion;
            mat->setResourceDirty(false);
        }
        return true;
    }

  private:
    template <typename THandle>
    THandle checkedSlot(uint32_t i, const std::vector<THandle>& slots, const char* which) const
    {
        if (!owns(i)) {
            YA_CORE_ERROR("material pool {} slot {} is outside its capacity {}", which, i, _capacity);
            return {};
        }
        return slots[i];
    }

    void rebuild(uint32_t capacity)
    {
        _resourceDSs.clear();

        if (_pool)
            _pool->resetPool();

        // One param DS for every material; the pool sizes below no longer scale with the
        // material count on the param side, only the resource side does.
        _pool = IDescriptorPool::create(
            _render,
            DescriptorPoolCreateInfo{
                .maxSets   = capacity + 1, // one param DS + N resource DSs
                .poolSizes = _poolSizeFn(capacity),
            });

        _paramDS = _pool->allocateDescriptorSets(_paramDSL);
        _pool->allocateDescriptorSets(_resourceDSL, capacity, _resourceDSs);
        _uploadedParamVersions.assign(capacity, 0);
        _uploadedResourceVersions.assign(capacity, 0);

        // The slot stride rounds the UBO struct up to the backend offset alignment.
        const uint32_t alignment = uniformUploadAlignment(_render);
        _slotSize                = static_cast<uint32_t>(
            ((sizeof(TParamUBO) + alignment - 1) / alignment) * alignment);

        // One arena sized for every slot. Created once at the max size we will use, since
        // rebuild replaces it whenever the capacity grows.
        _paramArena = _render->getResourceFactory()->createBuffer(
            BufferCreateInfo{
                .label         = "MaterialPool_ParamArena",
                .usage         = EBufferUsage::UniformBuffer,
                .size          = _slotSize * capacity,
                .memoryUsage   = EMemoryUsage::CpuToGpu,
            });

        // Binding 0 is a dynamic uniform buffer: range is one slot, offset 0. The draw
        // supplies the per-material offset at bind time.
        WriteDescriptorSet write;
        write.dstSet          = _paramDS;
        write.dstBinding      = 0;
        write.dstArrayElement = 0;
        write.descriptorType  = EPipelineDescriptorType::UniformBufferDynamic;
        write.descriptorCount = 1;
        write.bufferInfos     = {DescriptorBufferInfo(_paramArena->getHandle(), 0, _slotSize)};
        _render->getDescriptorHelper()->updateDescriptorSets({write}, {});

        _capacity = capacity;
    }
};

} // namespace ya

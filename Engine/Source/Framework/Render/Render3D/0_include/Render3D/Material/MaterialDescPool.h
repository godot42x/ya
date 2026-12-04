#pragma once
#include "Core/Base.h"
#include "RHI/Core/Buffer.h"
#include "RHI/Core/DescriptorSet.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "RHI/Render.h"
#include "RHI/RenderDefines.h"
#include <format>
#include <functional>
#include <vector>

namespace ya
{

/**
 * @brief Manages per-material descriptor sets and UBOs with dynamic capacity.
 *
 * Holds N param DSs (each backed by one UBO) + N resource DSs.
 * Grows by 2x when ensureCapacity() is called with more materials than the current cap.
 * UBO-to-paramDS rebinding is performed once on rebuild, not on every dirty flush.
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
    std::vector<stdptr<IBuffer>>     _paramUBOs;
    std::vector<DescriptorSetHandle> _paramDSs;
    std::vector<DescriptorSetHandle> _resourceDSs;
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

    DescriptorSetHandle paramDS(uint32_t i) const { return checkedSlot(i, _paramDSs, "param"); }
    DescriptorSetHandle resourceDS(uint32_t i) const { return checkedSlot(i, _resourceDSs, "resource"); }
    IBuffer*            paramUBO(uint32_t i) const { return owns(i) ? _paramUBOs[i].get() : nullptr; }

    /**
     * @brief Flush upload state for one material for this consumer.
     * @param forceUpdate  True when the pool was just rebuilt and all materials need a full update.
     * @param onParam      void(IBuffer* ubo, TMaterial* mat) — write UBO data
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
            onParam(_paramUBOs[idx].get(), mat);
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
        _paramDSs.clear();
        _resourceDSs.clear();

        if (_pool)
            _pool->resetPool();

        _pool = IDescriptorPool::create(
            _render,
            DescriptorPoolCreateInfo{
                .maxSets   = capacity * 2, // N param DSs + N resource DSs
                .poolSizes = _poolSizeFn(capacity),
            });

        _pool->allocateDescriptorSets(_paramDSL, capacity, _paramDSs);
        _pool->allocateDescriptorSets(_resourceDSL, capacity, _resourceDSs);
        _uploadedParamVersions.assign(capacity, 0);
        _uploadedResourceVersions.assign(capacity, 0);

        // Create UBOs for any new slots
        uint32_t prevCount = static_cast<uint32_t>(_paramUBOs.size());
        for (uint32_t i = prevCount; i < capacity; i++) {
            _paramUBOs.push_back(_render->getResourceFactory()->createBuffer(
                BufferCreateInfo{
                    .label         = std::format("MaterialPool_Param_UBO_{}", i),
                    .usage         = EBufferUsage::UniformBuffer,
                    .size          = sizeof(TParamUBO),
                    .memoryUsage = EMemoryUsage::CpuToGpu,
                }));
        }

        // Re-bind ALL UBOs to their new DSs (pool reset invalidated old bindings)
        std::vector<WriteDescriptorSet> writes;
        writes.reserve(capacity);
        for (uint32_t i = 0; i < capacity; i++) {
            writes.push_back(IDescriptorSetHelper::genSingleBufferWrite(
                _paramDSs[i], 0, EPipelineDescriptorType::UniformBuffer, _paramUBOs[i].get()));
        }
        _render->getDescriptorHelper()->updateDescriptorSets(writes, {});

        _capacity = capacity;
    }
};

} // namespace ya

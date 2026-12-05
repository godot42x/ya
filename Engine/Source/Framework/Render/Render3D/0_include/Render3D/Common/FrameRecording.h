#pragma once

#include "Core/Common/RetainedResource.h"
#include "RHI/Core/DescriptorSet.h"
#include "RHI/Core/FrameUploadArena.h"
#include "RHI/RenderDefines.h"
#include "Render3D/Common/SceneFamilyResources.h"
#include "Render3D/Common/ViewDescriptorSetAllocator.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace ya
{

class CommandBuffer;
struct IRender;
struct IRenderResourceFactory;
class FrameRecordingPool;

/// One frame's recording: command buffer, frame token, upload arena, transient
/// descriptor allocation, keepalives and finish state.
///
/// The recording IN PROGRESS -- the vehicle a pipeline records into, owned and
/// recycled by the pool. What a completed recording hands back is `RecordedFrame`
/// (the command buffer plus the identity it belongs to): the two names differ by
/// ROLE, not by tense, and neither is a submission -- finishing one seals the
/// recording and never queues a submit.
///
/// Persistent pipeline objects do not belong here. A recorded View contributes
/// one allocation keepalive; descriptor and upload slots stay with the recording.
class YA_RENDER_3D_API FrameRecording
{
    friend class FrameRecordingPool;

    uint64_t                         _frameToken  = 0;
    uint32_t                         _flightSlot = 0;
    CommandBuffer*                  _cmdBuf      = nullptr;
    FrameUploadArena*                _arena       = nullptr;
    FrameRecordingPool*              _pool        = nullptr;
    std::vector<RetainedResource>    _keepalives;
    std::vector<std::unique_ptr<SceneFamilyResources>> _families;
    bool                             _occupied = false;
    bool                             _finished = false;

  public:
    // Movable, not copyable: _families holds unique_ptrs.
    FrameRecording() = default;
    FrameRecording(FrameRecording&&) noexcept = default;
    FrameRecording& operator=(FrameRecording&&) noexcept = default;
    FrameRecording(const FrameRecording&) = delete;
    FrameRecording& operator=(const FrameRecording&) = delete;

    [[nodiscard]] uint64_t               frameToken() const { return _frameToken; }
    [[nodiscard]] uint32_t               flightSlot() const { return _flightSlot; }
    [[nodiscard]] CommandBuffer*        commandBuffer() const { return _cmdBuf; }
    [[nodiscard]] IRenderResourceFactory* resourceFactory() const;
    [[nodiscard]] bool                   occupied() const { return _occupied; }
    [[nodiscard]] bool                   isRecording() const { return _occupied && !_finished; }
    [[nodiscard]] bool                   isFinished() const { return _occupied && _finished; }
    [[nodiscard]] const std::vector<RetainedResource>& keepalives() const { return _keepalives; }

    [[nodiscard]] std::optional<FrameUploadArena::Allocation> allocateUpload(
        uint32_t size,
        uint32_t alignment);
    [[nodiscard]] DescriptorSetHandle allocateDescriptorSet(
        const stdptr<IDescriptorSetLayout>& layout,
        uint32_t                            descriptorsPerSet,
        EPipelineDescriptorType::T          type = EPipelineDescriptorType::UniformBuffer);
    [[nodiscard]] DescriptorSetHandle allocateDescriptorSetMultiType(
        const stdptr<IDescriptorSetLayout>& layout,
        std::vector<DescriptorPoolSize>     poolSizes);
    bool retain(RetainedResource resource);
    bool finish();

    SceneFamilyResources* allocateSceneFamily(
        const SceneViewFamilyKey& key);
    [[nodiscard]] SceneFamilyResources*       findSceneFamily(const SceneViewFamilyKey& key);
    [[nodiscard]] const SceneFamilyResources* findSceneFamily(const SceneViewFamilyKey& key) const;
    [[nodiscard]] uint32_t                    sceneFamilyCount() const
    {
        return static_cast<uint32_t>(_families.size());
    }
    [[nodiscard]] SceneFamilyResources* sceneFamilyAt(uint32_t index);
    [[nodiscard]] const SceneFamilyResources* sceneFamilyAt(uint32_t index) const;
};

/// Per-flight pool of live recordings. `MAX_FLIGHTS_IN_FLIGHT` is the GPU
/// fence axis, so a flight's recording is recycled only after the fence that
/// covers it retires. A new token on a flight drops the previous keepalives; the
/// same token is idempotent until finish().
class YA_RENDER_3D_API FrameRecordingPool
{
    struct DescriptorLane
    {
        ViewDescriptorSetAllocator allocator;
    };

    IRender*                                          _render = nullptr;
    IRenderResourceFactory*                           _factory = nullptr;
    std::unique_ptr<FrameUploadArena>                 _arena;
    std::vector<DescriptorLane>                       _descriptorLanes;
    std::array<FrameRecording, MAX_FLIGHTS_IN_FLIGHT> _flights{};

  public:
    bool init(IRender* render);
    bool init(IRenderResourceFactory& factory, IRender* render = nullptr);
    void destroy();
    void clear() { destroy(); }

    FrameRecording* acquire(
        uint32_t        flightSlot,
        uint64_t        frameToken,
        CommandBuffer* cmdBuf);

    [[nodiscard]] FrameRecording*       get(uint32_t flightSlot);
    [[nodiscard]] const FrameRecording* get(uint32_t flightSlot) const;
    [[nodiscard]] IRenderResourceFactory* resourceFactory() const { return _factory; }

    [[nodiscard]] DescriptorSetHandle allocateDescriptorSet(
        FrameRecording&                     recording,
        const stdptr<IDescriptorSetLayout>& layout,
        uint32_t                            descriptorsPerSet,
        EPipelineDescriptorType::T          type);
    [[nodiscard]] DescriptorSetHandle allocateDescriptorSetMultiType(
        FrameRecording&                     recording,
        const stdptr<IDescriptorSetLayout>& layout,
        std::vector<DescriptorPoolSize>     poolSizes);
};

} // namespace ya

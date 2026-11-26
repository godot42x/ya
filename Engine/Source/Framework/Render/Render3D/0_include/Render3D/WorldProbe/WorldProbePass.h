#pragma once

#include "Graph/RenderGraph.h"
#include "Render3D/WorldProbe/WorldProbeTypes.h"

#include "RHI/Core/Buffer.h"
#include "RHI/Core/DescriptorSet.h"
#include "RHI/Core/Pipeline.h"

#include <array>
#include <cstdint>
#include <memory>

#include <glm/glm.hpp>

namespace ya
{

struct IRender;
struct ICommandBuffer;

/// `render.worldProbe` — the GPU half of the world-space voxel probe.
///
/// Two dispatches per capture, over host-visible device buffers:
///   clear  — every hash slot becomes empty, counters zero
///   probe  — one thread per pixel of the final lit image, reprojected by depth
///
/// The pass owns no per-frame ring of its own beyond the descriptor sets: a
/// capture is collected before the next one is recorded, so at most one capture
/// is ever in flight, and "only the touched cells are read back" is literal --
/// the CPU maps the tables after the device is idle and decodes the entries the
/// touched list names.
class YA_RENDER_3D_API WorldProbePass
{
  public:
    void init(IRender* render);
    void destroy();

    /// Hands the previous capture's tables to the CPU recorder. Waits the device
    /// only when a capture is actually in flight.
    void collectCompletedCapture();

    /// Appends the clear + probe dispatches for an armed capture. Appends nothing
    /// unless a recording is running and this frame was armed for it.
    ///
    /// param bReverseViewportY the View's viewport convention: the depth buffer
    ///        is written through that flipped viewport, so the reprojection has to
    ///        apply the same flip the screen-space effects apply.
    /// \param bIsDisplayRoot whether this View is the one the host displays (the
    ///        frame the recorded image belongs to).
    void appendGraphPass(RenderGraph&      graph,
                         const glm::mat4&  view,
                         const glm::mat4&  projection,
                         bool              bReverseViewportY,
                         bool              bIsDisplayRoot,
                         RGTextureHandle   depth,
                         RGTextureHandle   litColor,
                         Extent2D          viewExtent,
                         uint64_t          viewId);

    [[nodiscard]] bool hasPendingCapture() const { return _bPendingCapture; }

  private:
    /// Creates the descriptor layout, the two pipeline layouts and the two compute
    /// pipelines on first use.
    void ensurePipelines();
    void ensureResources();
    void releaseResources();
    void writeStaticDescriptors();

    IRender*                      _render = nullptr;
    std::shared_ptr<IBuffer>      _tableBuffer;
    std::shared_ptr<IBuffer>      _touchedBuffer;
    std::shared_ptr<IBuffer>      _counterBuffer;
    std::shared_ptr<IBuffer>      _statsBuffer;
    std::shared_ptr<IDescriptorPool> _descriptorPool;

    stdptr<IDescriptorSetLayout> _probeDSL;
    stdptr<IPipelineLayout>      _probeLayout;
    stdptr<IPipelineLayout>      _clearLayout;
    stdptr<IComputePipeline>     _probePipeline;
    stdptr<IComputePipeline>     _clearPipeline;

    /// Two rings: the clear pass owns one that never changes (buffers only), the
    /// probe pass owns one whose image bindings are rewritten per capture. A set
    /// may not be updated while a recorded command buffer still binds it, which is
    /// why the probe's set is ringed by the device flight slot rather than shared.
    std::array<DescriptorSetHandle, 2> _clearSets{};
    std::array<DescriptorSetHandle, 2> _probeSets{};

    uint32_t _slotCount = 0;
    /// The settings the live table was sized from; a config change reallocates.
    WorldProbeSettings _tableSettings{};
    bool               _bWarnedUnsupportedBackend = false;

    bool     _bPendingCapture   = false;
    bool     _bLoggedFirstCapture = false;
    bool     _bSeenCapture        = false;
    uint32_t _pendingFrameIndex = 0;
    /// The device frame the in-flight capture was recorded in. A View family may
    /// build more than one graph for one device frame; only the first may dispatch,
    /// and a capture may never be collected in the frame that recorded it.
    uint64_t _pendingDeviceFrame = 0;
};

} // namespace ya
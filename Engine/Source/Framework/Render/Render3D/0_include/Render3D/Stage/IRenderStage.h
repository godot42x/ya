#pragma once

#include "Core/Common/Types.h"
#include "RHI/RenderDefines.h"
#include "Render3D/ViewRenderData.h"

#include <string>

namespace ya
{

struct IRender;
struct ICommandBuffer;
struct Scene;

/// Context passed to every RenderStage each frame.
struct RenderStageContext
{
    ICommandBuffer*        cmdBuf         = nullptr;
    /// The camera half of the View. A stage that only projects or rebuilds
    /// positions reads this and never touches frameData -- that is what makes
    /// "a stage sees only what it uses" true instead of aspirational.
    ViewCameraData         camera{};
    /// The geometry half, for the stages that draw the View's buckets.
    ViewGeometryData       geometry{};
    /// Transitional: the full View packet, for the stages that still draw from
    /// the buckets or the light list. A camera-only stage must not reach through
    /// it, and nothing new should be added here.
    const ViewRenderData* frameData      = nullptr;
    uint32_t               flightSlot     = 0;
    /// Frame-level facts, filled from the frame packet in one place (the
    /// pipelines' `beginViewRecording`) -- the single answer to "which frame
    /// is this", not a per-view copy.
    /// `hostTick` is the product tick (UBO `frameIdx`/animation axis); the
    /// device's GPU frame ordinal is a different counter and never reaches a
    /// stage.
    uint64_t               hostTick       = 0;
    float                  deltaTime      = 0.0f;
    /// Seconds since the host clock started -- the shader-facing frame UBO's
    /// `time`. Not the same as `deltaTime`.
    float                  timeSeconds    = 0.0f;
    Extent2D               viewExtent = {};
    Scene*                 derivedScene   = nullptr;
};

/// Base class for a render stage — a logical phase in the rendering pipeline.
///
/// A stage may own one or more graphics pipelines (multi-pipeline stage).
/// Per-flight resources (UBOs, descriptor sets) are managed by derived classes
/// as std::array<..., MAX_FLIGHTS_IN_FLIGHT>.
///
/// Naming: "RenderStage" instead of "RenderPass" to avoid confusion with VkRenderPass.
/// When a Render Graph is introduced later, its nodes can be called RGPass.
struct IRenderStage
{
    std::string _label;
    bool        bEnabled = true;

    explicit IRenderStage(std::string label) : _label(std::move(label)) {}
    virtual ~IRenderStage() = default;

    IRenderStage(const IRenderStage&)            = delete;
    IRenderStage& operator=(const IRenderStage&) = delete;
    IRenderStage(IRenderStage&&)                 = default;
    IRenderStage& operator=(IRenderStage&&)      = default;

    /// Initialize GPU resources (pipelines, descriptor sets, UBOs).
    virtual void init(IRender* render) = 0;

    /// Release all GPU resources.
    virtual void destroy() = 0;

    /// Upload UBOs, flush material dirty flags, update descriptor sets for this frame.
    /// Called once per frame before execute().
    virtual void prepare([[maybe_unused]] const RenderStageContext& ctx) {}

    /// Record draw commands into the command buffer.
    virtual void execute(const RenderStageContext& ctx) = 0;

    [[nodiscard]] const std::string& getLabel() const { return _label; }
};

} // namespace ya

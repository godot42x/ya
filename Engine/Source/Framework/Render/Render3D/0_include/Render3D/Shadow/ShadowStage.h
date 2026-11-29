#pragma once

#include "RHI/Core/Image.h"
#include "Graph/RenderGraph.h"
#include "Render3D/Common/RenderRecordingContext.h"
#include "Render3D/Common/FrameRecording.h"
#include "Render3D/Shadow/IShadowTechnique.h"
#include "Render3D/Common/ShadowSettings.h"
#include "Render3D/Stage/IRenderStage.h"
#include "Render3D/Shadow/ShadowGraphOutputs.h"

#include <memory>

namespace ya
{

// ═══════════════════════════════════════════════════════════════════════════
// ShadowStage (Facade)
//
// Thin IRenderStage wrapper that delegates to an IShadowTechnique.
// The pipeline calls applySettings() each frame with the current
// ShadowSettings from the App layer before prepare/execute.
// ═══════════════════════════════════════════════════════════════════════════

struct ShadowStage : public IRenderStage
{
    ShadowStage() : IRenderStage("Shadow") {}

    // ─── IRenderStage interface ──────────────────────────────────────
    void init(IRender* render) override;
    void destroy() override;
    void prepare(const RenderStageContext& ctx) override;
    /// Prepare one View's shadow frame resources. The returned token is what
    /// appendGraphPasses() needs; this stage keeps no "current View" of its own.
    [[nodiscard]] ShadowPreparedView prepareView(FrameRecording&           submission,
                                                RenderViewRecordingContext& view);
    void execute(const RenderStageContext& ctx) override;

    [[nodiscard]] IShadowTechnique* getTechnique() const { return _technique.get(); }

    // ─── Public API ──────────────────────────────────────────────────
    void refreshShadowResources(const std::shared_ptr<ImageResource>& directionalResource,
                                const std::shared_ptr<ImageResource>& pointResource,
                                const std::shared_ptr<ImageResource>& spotResource,
                                EFormat::T                           depthFormat,
                                Extent2D                             directionalExtent,
                                Extent2D                             pointExtent,
                                Extent2D                             spotExtent);
    [[nodiscard]] ShadowGraphOutputs appendGraphPasses(
        RenderGraph& graph,
        const RenderStageContext& ctx,
        const ShadowPreparedView& prepared,
        std::optional<RGPassHandle> dependency = std::nullopt);

    /// Apply shadow settings from App layer. Call each frame before prepare/execute.
    void applySettings(const ShadowSettings& settings);

  private:
    IRender* _render = nullptr;
    ShadowSettings        _settings;

    std::unique_ptr<IShadowTechnique> _technique;
};

} // namespace ya

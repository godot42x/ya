#include "Render3D/Shadow/ShadowStage.h"

#include "Render3D/Shadow/BasicShadowMap/BasicShadowMapTechnique.h"

#include "Core/Profiling/Instrumentor.h"

#include "RHI/Core/CommandBuffer.h"
#include "RHI/Render.h"
#include "Render3D/ViewRenderData.h"

namespace ya
{

// ═══════════════════════════════════════════════════════════════════════════
// IRenderStage interface
// ═══════════════════════════════════════════════════════════════════════════

void ShadowStage::init(IRender* render)
{
    _render = render;
    _technique = std::make_unique<BasicShadowMapTechnique>();
    _technique->init(render, _settings);
}

void ShadowStage::destroy()
{
    if (_technique) {
        _technique->destroy();
        _technique.reset();
    }
    _render = nullptr;
}

void ShadowStage::prepare(const RenderStageContext& ctx)
{
    (void)ctx;
    // Shadow GPU allocation requires a live FrameRecording via prepareView.
}

ShadowPreparedView ShadowStage::prepareView(FrameRecording&           submission,
                                            RenderViewRecordingContext& view)
{
    YA_PROFILE_FUNCTION();
    if (!view.frameData || !_technique || !_settings.isEnabled()) {
        return {};
    }
    return _technique->prepare(submission, view);
}

void ShadowStage::execute(const RenderStageContext& ctx)
{
    (void)ctx;
    // Shadow commands are recorded exclusively by the frame-graph orchestrator.
}

ShadowGraphOutputs ShadowStage::appendGraphPasses(
    RenderGraph& graph,
    const RenderStageContext& ctx,
    const ShadowPreparedView& prepared,
    std::optional<RGPassHandle> dependency)
{
    if (!ctx.frameData || !_technique || !_settings.isEnabled() || !prepared.valid()) return {};
    auto* basicShadowMapTechnique = dynamic_cast<BasicShadowMapTechnique*>(_technique.get());
    if (!basicShadowMapTechnique) return {};
    return basicShadowMapTechnique->appendGraphPasses(graph, ctx.flightSlot, *ctx.frameData, prepared, dependency);
}

// ═══════════════════════════════════════════════════════════════════════════
// Settings
// ═══════════════════════════════════════════════════════════════════════════

void ShadowStage::applySettings(const ShadowSettings& settings)
{
    _settings = settings;
    if (_technique) {
        _technique->applySettings(settings);
    }
}

// ═══════════════════════════════════════════════════════════════════════════
// Render target management
// ═══════════════════════════════════════════════════════════════════════════

void ShadowStage::refreshShadowResources(const std::shared_ptr<ImageResource>& directionalResource,
                                        const std::shared_ptr<ImageResource>& pointResource,
                                        const std::shared_ptr<ImageResource>& spotResource,
                                        EFormat::T                           depthFormat,
                                        Extent2D                             directionalExtent,
                                        Extent2D                             pointExtent,
                                        Extent2D                             spotExtent)
{
    YA_PROFILE_FUNCTION();
    auto* basicShadowMapTechnique = dynamic_cast<BasicShadowMapTechnique*>(_technique.get());
    if (basicShadowMapTechnique) {
        basicShadowMapTechnique->refreshShadowResources(directionalResource, pointResource, spotResource, depthFormat, directionalExtent, pointExtent, spotExtent);
    }
}

} // namespace ya

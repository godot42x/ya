#include "Render3D/Services/RenderPipelineController.h"

#include "Render3D/Common/RenderRuntimeHostServices.h"
#include "Render3D/Services/RenderSharedResourceProvider.h"
#include "Core/Log.h"
#include "Core/Profiling/Profiling.h"
#include "Core/Profiling/Instrumentor.h"
#include "RHI/Render.h"

namespace ya
{

// `toString(ERenderPipelineKind)` is the shared spelling of this name; the
// coordinator has no private one to keep in step with it.

void RenderPipelineController::init(const InitDesc& desc)
{
    YA_CORE_ASSERT(desc.render != nullptr, "RenderPipelineController requires a render backend");

    _render                = desc.render;
    _hostServices          = desc.hostServices;
    _sharedResourceProvider = desc.sharedResourceProvider;
    _debugRenderSystem     = desc.debugRenderSystem;
    _initialViewWidth      = desc.initialViewWidth;
    _initialViewHeight     = desc.initialViewHeight;
    _renderPipeline        = desc.initialPipeline;
    _pendingRenderPipeline = desc.initialPipeline;

    initActivePipeline();
}

void RenderPipelineController::shutdown()
{
    shutdownActivePipeline();
    _render                = nullptr;
    _hostServices          = nullptr;
    _sharedResourceProvider = nullptr;
    _debugRenderSystem     = nullptr;
    _initialViewWidth      = 0;
    _initialViewHeight     = 0;
    _pendingRenderTargetFormatCommands.clear();
}

bool RenderPipelineController::applyPendingChanges()
{
    const bool bRebuilt = applyPendingRenderPipelineSwitch();
    applyPendingRenderTargetFormatCommands();
    return bRebuilt;
}

IRenderPipeline* RenderPipelineController::getActivePipeline() const
{
    if (auto* pipeline = getSelectedForwardPipeline()) {
        return pipeline;
    }
    if (auto* pipeline = getSelectedDeferredPipeline()) {
        return pipeline;
    }
    if (_forwardPipeline) {
        return _forwardPipeline.get();
    }
    if (_deferredPipeline) {
        return _deferredPipeline.get();
    }
    return nullptr;
}

ForwardRenderPipeline* RenderPipelineController::getSelectedForwardPipeline() const
{
    if (_renderPipeline == ERenderPipeline::Forward && _forwardPipeline) {
        return _forwardPipeline.get();
    }
    return nullptr;
}

DeferredRenderPipeline* RenderPipelineController::getSelectedDeferredPipeline() const
{
    if (_renderPipeline == ERenderPipeline::Deferred && _deferredPipeline) {
        return _deferredPipeline.get();
    }
    return nullptr;
}

void RenderPipelineController::initActivePipeline()
{
    // The first build uses the init seed. Nothing resizes it afterwards: each
    // View's resources are sized from that View's own declaration.
    const int windowWidth  = _initialViewWidth;
    const int windowHeight = _initialViewHeight;

    if (_renderPipeline == ERenderPipeline::Forward) {
        initForwardPipeline(windowWidth, windowHeight);
    }
    else {
        initDeferredPipeline(windowWidth, windowHeight);
    }

}

void RenderPipelineController::initForwardPipeline(int viewWidth, int viewHeight)
{
    _forwardPipeline = ya::makeShared<ForwardRenderPipeline>();
    _forwardPipeline->init(ForwardRenderPipeline::InitDesc{
        .render            = _render,
        .viewWidth         = viewWidth,
        .viewHeight        = viewHeight,
        .shadowSettings    = _hostServices ? _hostServices->getShadowSettings() : nullptr,
        .debugRenderSystem = _debugRenderSystem,
    });
}

void RenderPipelineController::initDeferredPipeline(int viewWidth, int viewHeight)
{
    _deferredPipeline = ya::makeShared<DeferredRenderPipeline>();
    _deferredPipeline->init(DeferredRenderPipeline::InitDesc{
        .render                    = _render,
        .viewWidth                   = viewWidth,
        .viewHeight                   = viewHeight,
        .shadowSettings            = _hostServices ? _hostServices->getShadowSettings() : nullptr,
        .automationShadowOverrides = _hostServices ? _hostServices->getAutomationShadowOverrides() : nullptr,
        .environmentLightingDSL    = _sharedResourceProvider
                                         ? _sharedResourceProvider->getEnvironmentLightingDescriptorSetLayout()
                                         : nullptr,
        .debugRenderSystem         = _debugRenderSystem,
    });
}

void RenderPipelineController::shutdownActivePipeline()
{
    if (_forwardPipeline) {
        _forwardPipeline->shutdown();
        _forwardPipeline.reset();
    }
    if (_deferredPipeline) {
        _deferredPipeline->shutdown();
        _deferredPipeline.reset();
    }
}

bool RenderPipelineController::applyPendingRenderPipelineSwitch()
{
    if (_pendingRenderPipeline == _renderPipeline && !_pendingActivePipelineReload) {
        return false;
    }
    YA_PROFILE_FUNCTION_LOG();

    YA_CORE_INFO("{} render pipeline: {} -> {}",
                 _pendingActivePipelineReload ? "Reloading" : "Switching",
                 toString(_renderPipeline),
                 toString(_pendingRenderPipeline));

    shutdownActivePipeline();
    _renderPipeline = _pendingRenderPipeline;
    _pendingActivePipelineReload = false;
    initActivePipeline();
    return true;
}

void RenderPipelineController::requestRenderTargetFormat(const RenderTargetFormatCommand& command)
{
    if (command.format == EFormat::Undefined || command.owner == RenderTargetCatalog::Entry::EOwner::Presentation) {
        return;
    }

    _pendingRenderTargetFormatCommands.push_back(command);
}

void RenderPipelineController::applyPendingRenderTargetFormatCommands()
{
    if (_pendingRenderTargetFormatCommands.empty()) {
        return;
    }

    auto* pipeline = getActivePipeline();
    if (!pipeline) {
        _pendingRenderTargetFormatCommands.clear();
        return;
    }

    for (const auto& command : _pendingRenderTargetFormatCommands) {
        if (command.attachment == RenderTargetFormatCommand::EAttachment::Depth) {
            pipeline->setRenderTargetDepthFormat(command.owner, command.format);
        }
        else {
            pipeline->setRenderTargetColorFormat(command.owner, command.colorAttachmentIndex, command.format);
        }
    }
    _pendingRenderTargetFormatCommands.clear();
}

} // namespace ya

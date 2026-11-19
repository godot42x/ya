#include "Render3D/Deferred/DeferredResourceContext.h"

#include "RHI/Render.h"
#include "Core/Log.h"

namespace ya
{

DeferredResourceContext::~DeferredResourceContext()
{
    shutdown();
}

void DeferredResourceContext::init(IRender* render)
{
    YA_CORE_ASSERT(render, "DeferredResourceContext::init requires valid IRender");
    _render = render;

    // Initialize frame resource set (UBO pools, descriptor pools)
    _frameResources = std::make_unique<DeferredFrameResourceSet>();
    _frameResources->init(render);

    // Shadow maps initialized empty; rebuilt when shadow settings applied
}

void DeferredResourceContext::shutdown()
{
    if (_frameResources) {
        _frameResources->destroy();
        _frameResources.reset();
    }

    // ShadowMapResources destructor handles cleanup
    _shadowMaps = {};

    _render = nullptr;
}

void DeferredResourceContext::rebuildShadowMaps(const ShadowSettings& settings)
{
    YA_CORE_ASSERT(_render, "Cannot rebuild shadow maps without IRender");
    
    // Shadow map rebuild logic will be called at safe points
    // Currently shadow maps are rebuilt in DeferredRenderPipeline::captureShadowSettings
    // This method provides a centralized entry point for future refactoring
}

} // namespace ya

#include "Render3D/RenderRuntime.h"

#include "RHI/ShaderSlang/Processor.h"
#include "Render3D/Common/MaterialParamBindings.h"
#include "Render3D/Common/RenderRuntimeHostServices.h"
#include "Render3D/Profile/RenderProfile.h"
#include "Render3D/Services/DebugRenderSystem.h"
#include "Render3D/Services/MaterialRuntimeCache.h"
#include "RHI/Core/ImageResource.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "RHI/Core/Swapchain.h"
#include "RHI/NativeWindow.h"
#include "Render3D/Pipelines/BasicPostprocessing.h"
#include "Resource/AssetManager.h"
#include "Core/Common/DeferredDeletionQueue.h"
#include "Core/Log.h"
#include "Render/Resources/FontManager.h"
#include "Resource/Mesh/PrimitiveMeshCache.h"
#include "Core/ResourceRegistry.h"
#include "RHI/Backend/TextureLibrary.h"
#include "RHI/RenderDefines.h"

#include <string>

namespace ya
{

namespace
{

/// Where shader names resolve from, and therefore the one place both the loader and the watcher
/// point at: a second copy of this string would be a second shader tree.
constexpr std::string_view kShaderRoot = "Engine/Shader/Slang";

/// Where a compiled module is cached between runs. Neither a second truth nor a second tree: it is
/// derived from the root, and no one watches it.
constexpr std::string_view kShaderCacheRoot = "Engine/Intermediate/Shader/Slang";

} // namespace

DescriptorSetHandle RenderRuntime::getSceneSkyboxDescriptorSet(Scene* scene)
{
    return _sharedResourceProvider.getSceneSkyboxDescriptorSet(scene);
}

DescriptorSetHandle RenderRuntime::getSceneEnvironmentLightingDescriptorSet(Scene* scene)
{
    return _sharedResourceProvider.getSceneEnvironmentLightingDescriptorSet(scene);
}

EnvironmentLightingSceneResources RenderRuntime::resolveSceneEnvironmentLightingResources(Scene* scene) const
{
    return _sharedResourceProvider.resolveSceneEnvironmentLightingResources(scene);
}

bool RenderRuntime::init(const InitDesc& desc)
{
    YA_PROFILE_FUNCTION_LOG();
    YA_CORE_ASSERT(desc.hostServices != nullptr, "RenderRuntime init requires host services");

    initRuntimeState(desc);
    // The reason is already named by whoever refused (device creation or the tier check); a trap
    // here would print it and then die in the same place, which reads as a crash, not a refusal.
    return createDeviceServices(desc);
}

void RenderRuntime::initRuntimeState(const InitDesc& desc)
{
    _hostServices       = desc.hostServices;
    _offscreenScheduler = desc.offscreenScheduler;
    _clockState                 = desc.clockState;
    _environmentLightingProvider = desc.environmentLightingProvider;

    // The host states the backend it built its window for; the device is
    // created for that pairing. Both halves are recorded here because a
    // switch has to know what the window can present (its flags cannot
    // change), not only what the device is.
    currentRenderAPI = desc.renderAPI;
    _windowRenderAPI = desc.renderAPI;
    // Kept for the switch: rebuilding the device-bound services has to start
    // from the same description this device was built from.
    _savedInitDesc = desc;
    // A seed for the first pipeline build only: the first frame's View rect
    // replaces it. Not a "current viewport" -- see the member's declaration.
    _initialViewExtent = desc.initialViewExtent;
}

bool RenderRuntime::createDeviceServices(const InitDesc& desc)
{
    // One sequence for both callers: startup and a backend switch. A switch is
    // a teardown followed by this rebuild, so an order invented at the switch
    // site would diverge from the one a first run proves.
    initShaderSystems(desc);
    if (!initRenderBackend(desc)) {
        return false;
    }
    initDiagnostics(desc);
    initResourceCaches();
    if (!initSharedRenderResources()) {
        return false;
    }
    initSurfacePresentations();
    initCommandResources();
    initFrameServices();
    return _render != nullptr;
}

void RenderRuntime::initShaderSystems(const InitDesc& desc)
{
    // A device rebuild re-enters here (createDeviceServices is the one sequence for startup and a
    // backend switch). The service names a storage, so the old one goes before the new storage.
    _shaderHotReload.reset();

    _shaderStorage = std::make_shared<ShaderStorage>(ShaderProcessorFactory()
                                                         .withShaderStoragePath(kShaderRoot)
                                                         .withCachedStoragePath(kShaderCacheRoot)
                                                         .withProcessorFactory(&::ya::shader_slang::makeProcessor)
                                                         .FactoryNew());

    // Before preloadAsync, not after: a description is registered by being loaded, so a service
    // created afterwards would not know about anything the preload loaded.
    if (desc.bEnableShaderHotReload) {
        _shaderHotReload = std::make_unique<ShaderHotReload>(_shaderStorage, std::string(kShaderRoot));
    }

    std::vector<ShaderDesc> preload{
        ShaderDesc{.shaderName = "Unlit.slang"},
        ShaderDesc{.shaderName = "SimpleMaterial.slang"},
        ShaderDesc{
            .sourceMode = ShaderDesc::ESourceMode::StageFiles,
            .stageFiles = {
                ShaderDesc::StageFile{.stage = EShaderStage::Vertex, .file = "Sprite2DScreen.slang"},
                ShaderDesc::StageFile{.stage = EShaderStage::Fragment, .file = "Sprite2DScreen.slang"},
            },
        },
        ShaderDesc{.shaderName = "DebugPrimitiveLine.slang"},
        ShaderDesc{.shaderName = "DebugPrimitiveShape.slang"},
        ShaderDesc{.shaderName = "Skybox.slang"},
        ShaderDesc{.shaderName = "CombineShadowMappingGenerate.slang"},
        ShaderDesc{.shaderName = "Shadow/PointShadowCull.comp.slang"},
        ShaderDesc{.shaderName = "Shadow/PointShadowIndirect.slang"},
        ShaderDesc{.shaderName = "Misc/pbr_generate_brdf_lut.slang"},
    };
    // DebugRender is the one shader here that carries a geometry stage. A backend without one (the
    // GL compatible target) refuses the module by name, so preloading it asks for a failure on
    // every run: the capability bit decides whether the shader is requested at all.
    if (_render && _render->supportsGeometryShader()) {
        preload.push_back(ShaderDesc{.shaderName = "DebugRender.slang"});
    }
    _shaderStorage->preloadAsync(preload);
    _deleter.push("ShaderStorage", [this](void*)
                  { _shaderStorage.reset(); });
    if (_shaderHotReload != nullptr) {
        // Pushed after the storage, so LIFO teardown releases the service first: its destructor
        // detaches from the storage, and the storage's own teardown must not have removed the
        // observer it is detaching from.
        _deleter.push("ShaderHotReload", [this](void*)
                      { _shaderHotReload.reset(); });
    }
}

void RenderRuntime::initDiagnostics(const InitDesc& desc)
{
    // A capture diagnoses a named window, so this names the one the device was
    // created for instead of letting the service pick "the" window. With
    // several windows presenting, which one a capture targets becomes an
    // explicit app choice (`AB4-2d`).
    IRenderSurfaceContext* captureSurface = (_render && _startupWindow) ? _render->findSurface(*_startupWindow) : nullptr;
    _diagnostics.init(_render, captureSurface, desc.bEnableRenderDoc, desc.renderDocDllPath, desc.renderDocCaptureOutputDir);
    _deleter.push("RenderDiagnostics", [this](void*)
                  { _diagnostics.shutdown(); });
}

bool RenderRuntime::initRenderBackend(const InitDesc& desc)
{
    // The host hands its window in; creating one is not a render service. The
    // backend needs the surface before device pick (present support drives the
    // queue plan), so the window must exist by here -- not be created here.
    YA_CORE_ASSERT(desc.startupWindow != nullptr,
                   "RenderRuntime requires a startup window: the backend's queue plan is chosen from present targets");
    _startupWindow = desc.startupWindow;

    int pixelW = 0;
    int pixelH = 0;
    desc.startupWindow->getDrawableSize(pixelW, pixelH);
    // The backend snaps the swapchain to the surface's current extent anyway;
    // this names the drawable so the create-info carries no stale guess.
    const Extent2D surfaceExtent = (pixelW > 0 && pixelH > 0)
        ? Extent2D{.width  = static_cast<uint32_t>(pixelW),
                   .height = static_cast<uint32_t>(pixelH)}
        : desc.initialViewExtent;

    RenderCreateInfo renderCI{
        .renderAPI   = currentRenderAPI,
        .startupSurfaces = {
            StartupSurfaceDesc{
                .window      = desc.startupWindow,
                .swapchainCI = SwapchainCreateInfo{
                    .imageFormat        = EFormat::R8G8B8A8_UNORM,
                    .bVsync             = false,
                    .minImageCount      = 3,
                    // Presentation readback must be available even when the screenshot
                    // is requested at runtime through the control port, not only when
                    // a startup automation screenshot path was configured.
                    .bEnableTransferSrc = true,
                    .width              = surfaceExtent.width,
                    .height             = surfaceExtent.height,
                },
            },
        },
        .disabledGraphicsCards    = {},
        .pipelineShapeFingerprint = materialParamBindingFingerprint(),
    };

    _render = IRender::create(renderCI);
    if (!_render) {
        // A switch reaches here for a backend the driver refused; startup
        // reports the same thing through init()'s assertion. Neither invents a
        // fallback device.
        YA_CORE_ERROR("Failed to create a {} render device", ERenderAPI::getName(renderCI.renderAPI));
        return false;
    }
    // The device is the authority for which backend this renderer runs on: its
    // getAPI() answers what was actually constructed, so the runtime reads it
    // back instead of keeping a literal next to it.
    currentRenderAPI = _render->getAPI();
    // The backend consumes the shader service while building pipelines; the
    // runtime injects it right after backend creation so RHI/backend stay free
    // of host-layer lookups (initShaderSystems runs before this point).
    _render->setShaderStorage(_shaderStorage);
    return _render->init(renderCI);
}

void RenderRuntime::initResourceCaches()
{
    TextureLibrary::get().init(_render);
    AssetManager::get()->setRender(_render);
    PrimitiveMeshCache::get().setRender(_render);

    ResourceRegistry::get().registerCache(&PrimitiveMeshCache::get(), 100);
    ResourceRegistry::get().registerCache(&TextureLibrary::get(), 90);
    ResourceRegistry::get().registerCache(FontManager::get(), 80);
    ResourceRegistry::get().registerCache(AssetManager::get(), 70);
}

bool RenderRuntime::initSharedRenderResources()
{
    _sharedResourceProvider.init(_render, _environmentLightingProvider);

    _deleter.push("RenderBindings", [this](void*)
                  { _sharedResourceProvider.shutdown(); });

    _shaderStorage->waitForPreload();
    // Compile check for the Forward lit path: PhongLit.slang is warmed here so a
    // broken shader surfaces during init instead of at first pipeline build.
    _shaderStorage->validate(ShaderDesc{.shaderName = "PhongLit.slang"});

    // The tier decides the first pipeline, and it is a device fact: a backend without SSBO, compute
    // or a push-constant stage can only run the forward path. A host that named one has already
    // been asked to, so this only fills the unset case.
    // The host may name one outright; otherwise the tier names it and the device confirms it. A
    // backend without compute/SSBO keeps the forward path, and says so once instead of drawing a
    // pipeline it cannot record.
    const RenderProfile&   profile        = currentRenderProfile();
    const RenderCapabilities& capabilities = _render->getCapabilities();
    ERenderPipelineKind    initialPipeline = _savedInitDesc.renderPipeline.value_or(profile.pipeline);
    if (!profile.deviceCanRunPipeline(capabilities.computeShader, capabilities.storageBuffer)) {
        YA_CORE_WARN("[render] tier '{}' asks for {}; this device has no compute/SSBO, running Forward",
                     profile.name,
                     toString(profile.pipeline));
        initialPipeline = ERenderPipelineKind::Forward;
    }
    _pipelineCoordinator.init(RenderPipelineController::InitDesc{
        .render                = _render,
        .hostServices          = _hostServices,
        .sharedResourceProvider = &_sharedResourceProvider,
        .debugRenderSystem     = &DebugRenderSystem::get(),
        .initialViewWidth      = static_cast<int>(_initialViewExtent.width),
        .initialViewHeight     = static_cast<int>(_initialViewExtent.height),
        .initialPipeline       = initialPipeline,
    });

    // A run states the tier it selected and whether the device can back it: the table has more than
    // one row, so "this build runs frontier" is an assumption unless the run says so.
    const bool bBaseVertexDraw = _render != nullptr && _render->getCapabilities().baseVertexDraw;
    YA_CORE_INFO("[render] tier='{}' requiresBaseVertexDraw={} deviceBaseVertexDraw={} pipeline={}",
                  profile.name,
                  profile.requiresBaseVertexDraw,
                  bBaseVertexDraw,
                  toString(initialPipeline));
    // A tier the device cannot back cannot run: the index encoding it asks for addresses a base
    // vertex the device does not have, which draws garbage rather than failing. Refuse here, where
    // the reason is a device fact, instead of letting ScreenDrawPipelines::init assert further down.
    if (const std::string_view refusal = renderTierRefusal(bBaseVertexDraw); !refusal.empty()) {
        YA_CORE_ERROR("tier '{}' cannot run here: {}", profile.name, refusal);
        return false;
    }

    // The 2D batcher cannot see the tier table (render-2d sits below render-3d), so the tier's index
    // strategy is handed to it here, once, where both are visible.
    _screenDrawPipelines.init(_render, profile.screenIndexStrategy());
    _worldDrawPipelines.init(_render);
    return true;
}

void RenderRuntime::initSurfacePresentations()
{
    // Present targets are built on demand, one per surface the host actually
    // presents through (see acquireSurfacePresentation), so there is no GPU work
    // at init and no surface is privileged. What is registered here is only their
    // teardown, so every surface's imported images and format-specific write
    // pass are destroyed before the render backend, in the same ordered stack as
    // the rest of the device resources.
    _deleter.push("SurfacePresentations", [this](void*)
                  {
        for (auto& presentation : _surfacePresentations) {
            if (presentation) {
                presentation->shutdown();
            }
        }
        _surfacePresentations.clear(); });
}

SurfaceId RenderRuntime::surfaceIdOf(IRenderSurfaceContext& surface) const
{
    // The device's registry is the answer to "which surface is this"; a device
    // that has none (an uninitialized state, or a caller's stand-in surface)
    // cannot name it, which is an answer too.
    return _render ? _render->findSurfaceId(surface) : SurfaceId{};
}

SurfacePresentation* RenderRuntime::findSurfacePresentation(SurfaceId id) const
{
    if (!id.valid()) {
        return nullptr;
    }
    for (const auto& presentation : _surfacePresentations) {
        if (presentation && presentation->id() == id) {
            return presentation.get();
        }
    }
    return nullptr;
}

SurfacePresentation& RenderRuntime::acquireSurfacePresentation(SurfaceId id, IRenderSurfaceContext& surface)
{
    if (SurfacePresentation* existing = findSurfacePresentation(id)) {
        return *existing;
    }

    auto presentation = std::make_unique<SurfacePresentation>();
    presentation->init(SurfacePresentation::InitDesc{
        .render  = _render,
        .present = &surface,
        .id      = id,
    });

    _surfacePresentations.push_back(std::move(presentation));
    return *_surfacePresentations.back();
}

void RenderRuntime::reconcileSurfacePresentations()
{
    if (_surfacePresentations.empty()) {
        return;
    }

    // A present target is only meaningful while its surface is: its images are
    // imported views of that window's swapchain. Releasing it here keeps the
    // table from answering a later window that happens to own the same address.
    std::erase_if(_surfacePresentations,
                  [this](const std::unique_ptr<SurfacePresentation>& presentation)
                  {
                      if (!presentation) {
                          return true;
                      }
                      const SurfaceId id = presentation->id();
                      // An entry acquired without a registry id (a device with no
                      // backend) has nothing to reconcile against.
                      if (!id.valid()) {
                          return false;
                      }
                      if (_render && _render->findSurface(id) == presentation->surface()) {
                          return false;
                      }
                      presentation->shutdown();
                      return true;
                  });
}

void RenderRuntime::initCommandResources()
{
    std::vector<stdptr<CommandBuffer>> cmdBufs;
    _render->allocateCommandBuffers(MAX_FLIGHTS_IN_FLIGHT, cmdBufs);
    _commandBuffers.assign(cmdBufs.begin(), cmdBufs.end());
    _deleter.push("CmdBufs", [this](void*)
                  {
        _commandBuffers.clear(); });

    if (!_submissions.init(_render)) {
        YA_CORE_ERROR("RenderRuntime failed to initialize the submission pool");
    }
    if (_render && _render->getResourceFactory()) {
        _viewTargets.init(*_render->getResourceFactory());
    }
    _deleter.push("FrameRecordingPool", [this](void*)
                  { _submissions.destroy(); });

    _offscreen.init(_render);
    _deleter.push("OffscreenTaskService", [this](void*)
                  { _offscreen.shutdown(); });
}

void RenderRuntime::initFrameServices()
{
    // The device's overlap depth is the one ring-size source; a literal here
    // would disagree with `kFramesInFlight` the moment the knob moves.
    DeferredDeletionQueue::get().init(kFramesInFlight);

    // Owned derived-processing systems: gameplay resource binding and the
    // environment-lighting/terrain processors live with the render runtime
    // (injected narrow services only; never located through the Host).
    _gameplayResourceBinding = std::make_unique<GameplayResourceBinding>();
    _gameplayResourceBinding->setHostTickProvider([this]() { return getHostTick(); });
    _gameplayResourceBinding->init();

    _environmentLightingProcessor = std::make_unique<EnvironmentLightingProcessor>();
    _environmentLightingProcessor->setRender(_render);
    _environmentLightingProcessor->setHostTickProvider([this]() { return getHostTick(); });
    if (_hostServices) {
        _environmentLightingProcessor->setOffscreenJobQueueService(_hostServices->getOffscreenJobQueueService());
    }
    _environmentLightingProcessor->init();

    _terrainProcessor = std::make_unique<TerrainProcessor>();
    _terrainProcessor->setRender(_render);
    _terrainProcessor->setHostTickProvider([this]() { return getHostTick(); });
    _terrainProcessor->init();
}

void RenderRuntime::shutdown(bool bRenderAlreadyIdle)
{
    if (_render && !bRenderAlreadyIdle) {
        _render->waitIdle();
    }

    // Before the device goes away: a file that changes during teardown (the pipeline cache is
    // written there) must not start a recompile that would touch a destroyed device.
    if (_shaderHotReload) {
        _shaderHotReload->shutdown();
    }

    releaseDeviceBoundState();
    destroyRenderBackend();
}

void RenderRuntime::releaseDeviceBoundState()
{
    _submissions.clear();
    _viewTargets.clear();
    _pipelineCoordinator.shutdown();
    _screenDrawPipelines.destroy();
    _worldDrawPipelines.destroy();
    // Owned derived-processing systems must release their GPU resources
    // before the render backend is destroyed.
    if (_environmentLightingProcessor) {
        _environmentLightingProcessor->shutdown();
        _environmentLightingProcessor.reset();
    }
    if (_terrainProcessor) {
        _terrainProcessor->shutdown();
        _terrainProcessor.reset();
    }
    if (_gameplayResourceBinding) {
        _gameplayResourceBinding->shutdown();
        _gameplayResourceBinding.reset();
    }
    getDebugRenderSystem().destroy();
    shutdownRuntimeServices();
    _deleter.clear();
    // The debug catalog cache holds image and view handles, and their
    // destructors release GPU memory through the backend. The runtime outlives
    // shutdown() (the subsystem resets it afterwards), so this is the last point
    // where letting them go still reaches a live backend.
    _viewportDebugCache = {};
}

void RenderRuntime::shutdownRuntimeServices()
{
    YA_CORE_ASSERT(!_pipelineCoordinator.hasAnyPipeline(),
                   "shutdownRuntimeServices requires active pipelines to be torn down first");

    AssetManager::get()->setRender(nullptr);
    PrimitiveMeshCache::get().setRender(nullptr);
    ResourceRegistry::get().clearAll();
    MaterialRuntimeCache::clearShared();
}

void RenderRuntime::destroyRenderBackend()
{
    if (!_render) {
        return;
    }

    _skinningCache.clear();
    DeferredDeletionQueue::get().flushAll();

    _render->destroy();
    delete _render;
    _render = nullptr;
}

void RenderRuntime::resetSkyboxPool()
{
    _sharedResourceProvider.resetSkyboxPool();
}

void RenderRuntime::resetEnvironmentLightingPool()
{
    _sharedResourceProvider.resetEnvironmentLightingPool();
}

} // namespace ya

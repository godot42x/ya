#include "GameRuntime/App.h"
#include "Render3D/Profile/RenderProfile.h"
#include "GameRuntime/Script/GameplayLua.h"
#include "GameRuntime/Script/GameplayScriptFunctions.h"
#include "GameRuntime/AppRenderState.h"
#include "GameRuntime/AppSceneServices.h"
#include "GameRuntime/Bootstrap/GameRuntimeBootstrap.h"
#include "GameRuntime/Lifecycle/AppAutomation.h"
#include "GameRuntime/Automation/AppAutomationControlService.h"
#include "GameRuntime/Lifecycle/FPSCtrl.h"
#include "GameRuntime/Lifecycle/WindowTitle.h"
#include "GameRuntime/Settings/RenderBackendSetting.h"
#include "GameRuntime/Settings/UiFontSettings.h"
#include "GUI/Host/AppBootstrap.h"
#include "RHI/NativeWindow.h"

#include "Core/Config/ConfigManager.h"
#include "Core/Os/Os.h"

#include "Core/Async/TaskQueue.h"
#include "Core/Log.h"
#include "Core/Profiling/Profiling.h"
#include "Core/StackTrace.h" // installFatalSignalHandler()

#include <format>
#include <stdexcept>
#include "Core/Profiling/StaticInitProfiler.h"
#include "App/Module/ProjectDescriptor.h"
#include "Core/System/FileWatcher.h"

#include "ECS/Linkage/LinkageFramework.h"
#include "Render/Adapters/Companion/CompanionManager.h"
#include "Render/Adapters/Companion/RenderCompanionSpecs.h"
#include "Render/Adapters/Material/MaterialRenderLinkageRule.h"
#include "ECS/Systems/Components/CameraComponent.h"
#include "ECS/Systems/Components/DirectionalLightComponent.h"
#include "ECS/Systems/Components/PointLightComponent.h"
#include "ECS/Systems/Components/SpotLightComponent.h"
#include "ECS/Systems/WorldScriptRuntime.h"
#include "ECS/System/RayCastMousePickingSystem.h"
#include "ECS/Systems/JSScriptingSystem.h"
#include "Core/Scripting/ScriptApiRegistry.h"
#include "Core/Scripting/ScriptApiAsset.h"
#include "Render3D/Services/GameplayResourceBinding.h"
#include "Render3D/EnvironmentLighting/EnvironmentLightingProcessor.h"
#include "Render3D/Services/EnvironmentLightingResultProvider.h"
#include "Render3D/Terrain/TerrainProcessor.h"
#include "ECS/Systems/TransformSystem.h"
#include "Physics/PhysicsSystem.h"

#include "Resource/AssetManager.h"
#include "Render/Resources/FontManager.h"
#include "Audio/AudioSystem.h"

#include "Render3D/Material/MaterialFactory.h"

#include "ECS/Systems/AnimationSystem.h"
#include "Scene2D/SpriteAnimationSystem.h"
#include "Scene2D/ParticleSystem.h"
#include "Physics2D/Physics2DSystem.h"

#include "Scene/Core/Scene.h"
#include "Scene/Runtime/SceneManager.h"
#include "RHI/NativeWindow.h"
#include "GUI/Host/NativeWindowManager.h"
#include "Render3D/RenderRuntime.h"

#include <algorithm>
#include <format>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <utility>

#if defined(_WIN32)
    #include <windows.h>
#endif

namespace ya
{

namespace
{

/// Standalone game only. The editor window must not inherit a game-derived
/// minimum. No reference resolution means no minimum.
void applyStandaloneGameWindowMinimum(App& app, INativeWindow* window)
{
    if (!window || app.getDesc().bEditor || !app.getGameUIHost()) {
        return;
    }
    const glm::uvec2 ref = app.getGameUIHost()->referenceResolution();
    std::optional<FUIReferenceResolution> resolution;
    if (ref.x > 0 && ref.y > 0) {
        resolution = FUIReferenceResolution{.width = ref.x, .height = ref.y};
    }
    const auto minimum = gameWindowMinimumSize(resolution);
    if (!minimum) {
        return;
    }
    const int minWidth  = static_cast<int>(minimum->width);
    const int minHeight = static_cast<int>(minimum->height);
    if (!window->setMinimumSize(minWidth, minHeight)) {
        return;
    }
    int width  = 0;
    int height = 0;
    window->getWindowSize(width, height);
    const int clampedWidth  = std::max(width, minWidth);
    const int clampedHeight = std::max(height, minHeight);
    if (clampedWidth != width || clampedHeight != height) {
        window->setWindowSize(clampedWidth, clampedHeight);
    }
}

/// A run with nobody in front of it must not move the machine user's Space or
/// activate the application. A visible window -- even a non-focusable one at
/// the display edge -- still makes macOS bring its Space forward when the
/// window is mapped. Keep scripted runs hidden instead: rendering and the
/// viewport screenshot path do not need a mapped window.
void keepNoFocusWindowHidden(INativeWindow* window)
{
    if (window == nullptr) {
        return;
    }
    if (!window->hide()) {
        YA_CORE_WARN("[App] no-focus window could not be hidden");
        return;
    }
    YA_CORE_INFO("[App] no-focus window stays hidden; the run will not take focus or change Spaces");
}

} // namespace

std::string App::resolveStartupScenePath(const AppDesc& appDesc)
{
    if (appDesc.automation.scenePath) {
        return *appDesc.automation.scenePath;
    }
    return appDesc.defaultScenePath.value_or("");
}

void App::init(AppDesc ci)
{
    App& app = *this;
    YA_PROFILE_FUNCTION_LOG();
    app._ci = std::move(ci);
    YA_CORE_ASSERT(App::_instance == nullptr, "Only one instance of App is allowed");
    App::_instance = &app;

    handleSystemSignals();
    {
        YA_PROFILE_SCOPE_LOG("Init Config");

        {
            YA_PROFILE_SCOPE_LOG("Process Bootstrap");
            AppBootstrap::initializeProcessCore();
            GameRuntimeBootstrap::initializeVirtualFileSystem();
        }
        if (app._ci.projectPath) {
            const auto descriptor = FProjectDescriptor::load(*app._ci.projectPath);
            app.applyProjectDescriptor(descriptor);
        }
        ConfigManager::get().init();
        ConfigManager::get().openDocument(
            "engine",
            "Engine/Config/Engine.jsonc",
            Config::OpenDocumentOptions{
                .bPersistIfMissing = false,
                .bReadOnly         = true,
            });
        ConfigManager::get().openDocument(
            "runtime",
            "Engine/Saved/Config/Runtime.json",
            Config::OpenDocumentOptions{
                .bPersistIfMissing = true,
                .bReadOnly         = false,
            });
        // UI-wide preferences (font face today, text scale / density later).
        // A document of its own rather than a corner of "editor": the face
        // applies to the runtime shell and the workbench too, and "editor" only
        // exists when the editor module is loaded.
        ConfigManager::get().openDocument(
            ui_font_settings::kConfigDocument,
            "Engine/Saved/Config/Ui.json",
            Config::OpenDocumentOptions{
                .bPersistIfMissing = true,
                .bReadOnly         = false,
            });
        profiling::StaticInitProfiler::ensureStarted();
        profiling::StaticInitProfiler::refOBJ();
        app.configureModules();
        profiling::StaticInitProfiler::recordEnd();

        AppAutomation::loadConfig(app._ci);

        auto& configManager           = ConfigManager::get();
        app._ci.bEnableRenderDoc      = app._ci.bEnableRenderDoc || configManager.getOr<bool>("engine", "enableRenderDoc", false);
        app._ci.disabledGraphicsCards = configManager.getOr<std::vector<std::string>>("engine", "disableGraphicsCards", app._ci.disabledGraphicsCards);
        // The backend recorded for the next launch is consumed HERE, at the one moment the choice
        // can still become this process's device: after the config documents are open and before
        // the window is created or the renderer built. `--render-api` wins when it was EXPLICITLY
        // given -- a command line is a statement about THIS run, the stored value is a statement
        // about the next one. When the command line was silent, AppDesc::init filled in this
        // build's default, so the stored choice is what replaces that default here.
        if (!app._ci.bRenderAPIExplicit) {
            if (const ERenderAPI::T recorded = render_backend_setting::stored(); recorded != ERenderAPI::None) {
                app._ci.renderAPI = recorded;
                YA_CORE_INFO("startup backend: {} (recorded for the next launch)",
                             ERenderAPI::getName(recorded));
            }
        }
        AppAutomation::applyStartupOverrides(app._ci);
        AppAutomation::applyLogOverrides(app._ci);
        // Strict tick means the same thing from every entry point. `--screenshot-frame` on the
        // command line and a screenshot document both only set the fields; freezing the clock
        // belongs to neither parser, so it is armed once here from the settled state. Loading must
        // not count as animation time. (The pinned frame's pose comes from the settle-time clock
        // reset plus the fixed tick delta; this keeps the load out of the clock before that.)
        if (app._ci.automation.bScreenshotStrictTick && app._ci.automation.screenshotTick > 0) {
            SkeletonAnimationSystem::holdAdvance(true);
        }
    }

    {
        YA_PROFILE_SCOPE_LOG("Init Default");

        app.inputManager.init();
        FileWatcher::init();
        MaterialFactory::init();
        // Open the audio device once. No hardware (headless CI) logs a warning
        // and every audio call stays a no-op.
        (void)AudioSystem::get().init();
        AssetManager::setFrameTaskSink([&app](std::function<void()> task)
        {
            app.getTaskManager().registerTickTask(std::move(task));
        });
        TaskQueue::get().start(/*numThreads=*/2);
        profiling::beginRuntimeSession(app._ci);
        if (ConfigManager::get().hasDocument("automation")) {
            AppAutomation::applyRuntimeOverrides(app);
        }
    }

    app._nativeWindowManager = std::make_unique<NativeWindowManager>();
    YA_CORE_ASSERT(app._nativeWindowManager->init(), "Failed to initialize NativeWindowManager");

    // The app names its window before the device exists: visibility, chrome and
    // icon policy never reach the renderer, which only binds a startup surface
    // to the window handed to it. The editor's launch flow owns window phases:
    // without a project the editor shell stays hidden while a dedicated
    // browser / splash window leads, and shows this window once a project is
    // open -- the hidden policy lives in getOrCreateMainNativeWindow so every
    // caller agrees.
    // The backend is one host decision, not two: the window's platform flags
    // are fixed at creation, so the device this app builds must be created for
    // exactly the backend it built the window for. Stated here once and used by
    // both facts below.
    const ERenderAPI::T hostRenderAPI = app._ci.renderAPI;
    INativeWindow* mainWindow = app.getOrCreateMainNativeWindow(WindowCreateInfo{
        .index      = 0,
        .renderAPI  = hostRenderAPI,
        .title      = app._ci.title,
        .width      = static_cast<uint32_t>(app._ci.width),
        .height     = static_cast<uint32_t>(app._ci.height),
        .scale      = 1.0f,
        .bResizable = true,
        // A scripted run must not pull focus away from the machine user; it
        // stays hidden as well as non-focusable (see keepNoFocusWindowHidden).
        .bNotFocusable = app._ci.automation.bNoFocus,
        .bHidden       = app._ci.automation.bNoFocus || (app._ci.bEditor && !app._ci.projectPath.has_value()),
    });
    if (app._ci.automation.bNoFocus) {
        keepNoFocusWindowHidden(mainWindow);
    }

    RenderRuntime* runtime = app._renderSubsystem->createRuntime();
    const bool bRenderStarted = runtime->init(RenderRuntime::InitDesc{
        .hostServices = &app,
        .offscreenScheduler = &app.getTaskManager(),
        .clockState = &app.renderState().hostSettings.clock,
        // Narrow read-only environment-lighting result provider: Render3D
        // consumes derived-resource handles through this contract instead of
        // locating the processor via the App singleton.
        .environmentLightingProvider = EnvironmentLightingResultProvider{
            .resolveSceneSkyboxResource = [&app](Scene* scene) -> std::shared_ptr<ImageResource> {
                auto* envProcessor = app.getEnvironmentLightingProcessor();
                return envProcessor ? envProcessor->resolveSceneSkyboxResource(scene) : nullptr;
            },
            .resolveSceneEnvironmentLightingResources = [&app](Scene* scene) -> EnvironmentLightingSceneResources {
                auto* envProcessor = app.getEnvironmentLightingProcessor();
                return envProcessor ? envProcessor->resolveSceneEnvironmentLightingResources(scene)
                                    : EnvironmentLightingSceneResources{};
            },
        },
        .startupWindow = mainWindow,
        // The backend the host's window was created for (see hostRenderAPI
        // above): the renderer binds a device to this pairing, it does not
        // choose it.
        .renderAPI = hostRenderAPI,
        // The first Visible extent, stated by the host before any View declares one.
        .initialViewExtent = Extent2D{
            .width  = static_cast<uint32_t>(app._ci.width),
            .height = static_cast<uint32_t>(app._ci.height),
        },
        // The pipeline the first frame runs, decided before anything builds.
        .renderPipeline = app._ci.pipeline,
        .bEnableRenderDoc = app._ci.bEnableRenderDoc,
        .renderDocDllPath = app._ci.renderDocDllPath,
        .renderDocCaptureOutputDir = app._ci.renderDocCaptureOutputDir,
        // Editing a shader is an editor activity; a shipped run has no source tree to watch. The
        // switch is the same kind of development tool as a RenderDoc capture.
        .bEnableShaderHotReload = app._ci.bEditor,
    });
    if (!bRenderStarted) {
        // The runtime named the reason (refused tier, or a device that could not be created). A
        // tier the device cannot encode must not reach a frame: that draws garbage, it does not fail.
        app.failStartup("render runtime could not start; see the error above");
        return;
    }
    // The coordinator records through that device, so it exists exactly while
    // the device does; the subsystem clears it before the device.
    app._renderSubsystem->createCoordinator();
    // The game viewport is one of the view owners; the App keeps the list it
    // collects from each tick (the editor registers its own on attach).
    app._gameViewProducer.bind(app);
    app.addSceneViewProducer(app._gameViewProducer);
    if (ConfigManager::get().hasDocument("automation")) {
        AppAutomation::applyRuntimeOverrides(app);
    }
    if (auto* render = app.getRenderServices().getRender()) {
        if (mainWindow) {
            app.renderState().hostSurfaceId = render->findSurfaceId(*mainWindow);

            app.inputRouter.setWindow(mainWindow);
            applyStandaloneGameWindowMinimum(app, mainWindow);

            // Seed to the drawable so the first frame is 1:1 with the swapchain.
            // A later resize keeps that match. An explicit resolution (automation)
            // goes through setRenderResolution and then stretches.
            app.adoptMainWindowDrawable();

            // Label the window with the device that actually came up, now that
            // the backend can report it. A label is set once, where the fact
            // exists, instead of being re-formatted every tick by the app loop
            // through a backend downcast (see `IRender::getDeviceInfo`).
            if (!app._ci.title.empty()) {
                mainWindow->setTitle(runtimeWindowTitle(app._ci.title, render->getAPI(),
                                                        render->getDeviceInfo().name));
            }
        }
    }

    app._sceneManager = new SceneManager();
    // Scene registers itself with the lifecycle host through the injected
    // ISceneLifecycleHost seam (scene-core); no App access from Scene.
    Scene::setLifecycleHost(app._sceneManager);
    app._sceneManager->onSceneInit.addLambda(&app, [&app](Scene* scene)
                                             { app.handleSceneInit(scene); });
    app._sceneManager->onSceneActivated.addLambda(&app, [&app](Scene* scene)
                                                  { app.handleSceneActivated(scene); });
    app._sceneManager->onSceneDestroy.addLambda(&app, [&app](Scene* scene)
                                                { app.handleSceneDestroy(scene); });
    app._deleter.push("SceneManager", [&app](void*)
                      {
        Scene::setLifecycleHost(nullptr);
        delete app._sceneManager;
        app._sceneManager = nullptr; });

    // Restore persisted frame pacing (saved by the editor's runtime tools).
    // The defaults preserve the previous engine behavior when nothing was
    // persisted; in editor runs the "editor" document is already open here.
    FPSControl::get()->bEnable = ConfigManager::get().getOr<bool>("editor", "runtime.framePacing.enabled", true);
    FPSControl::get()->setFPSLimit(ConfigManager::get().getOr<float>("editor", "runtime.framePacing.fpsLimit", 120.0f));

    auto sys3 = ya::makeShared<TransformSystem>();
    sys3->setSceneProvider([&app]() -> Scene*
    {
        return app.getSceneServices().getActiveScene();
    });
    sys3->init();
    app._systems.emplace_back(sys3, ESystemTickGroup::Engine);
    auto sys4 = ya::makeShared<SkeletonAnimationSystem>();
    sys4->setSceneProvider([&app]() -> Scene*
    {
        return app.getSceneServices().getActiveScene();
    });
    // Pose sampling is only worth doing for a Scene somebody draws: the honest
    // input is what the renderer produced last tick, not a viewport switch. One
    // tick of lag is inherent -- systems run before views are declared.
    sys4->setTickPolicy([&app]()
    {
        Scene* activeScene = app.getSceneServices().getActiveScene();
        return !activeScene || app.getRenderServices().wasSceneRenderedLastTick(activeScene);
    });
    sys4->init();
    app._systems.emplace_back(sys4, ESystemTickGroup::Simulation);
    auto spriteAnimation = ya::makeShared<SpriteAnimationSystem>();
    spriteAnimation->_sceneProvider = [&app]() -> Scene*
    {
        return app.getSceneServices().getActiveScene();
    };
    // Authored uvRect is serialized: animate only a running game, never a
    // scene open for editing.
    spriteAnimation->_tickPolicy = [&app]()
    {
        return app.isRuntimeMode() || app.isSimulationMode();
    };
    spriteAnimation->init();
    app._systems.emplace_back(spriteAnimation, ESystemTickGroup::Simulation);
    auto particleSystem = ya::makeShared<ParticleSystem>();
    particleSystem->_sceneProvider = [&app]() -> Scene*
    {
        return app.getSceneServices().getActiveScene();
    };
    // Live particles are simulation state; only a running game accumulates them.
    particleSystem->_tickPolicy = [&app]()
    {
        return app.isRuntimeMode() || app.isSimulationMode();
    };
    particleSystem->init();
    app._systems.emplace_back(particleSystem, ESystemTickGroup::Simulation);
    auto sys5 = ya::makeShared<LinkageFramework>();
    // Light billboard policy is injected here (Host owns the config source);
    // the adapter never reaches Host/Config.
    LightBillboardPolicy billboardPolicy;
    billboardPolicy.point.enabled          = ConfigManager::get().getOr<bool>("editor", "lightBillboards.point.enabled", billboardPolicy.point.enabled);
    billboardPolicy.point.screenSizePixels = ConfigManager::get().getOr<float>("editor", "lightBillboards.point.screenSizePixels", billboardPolicy.point.screenSizePixels);
    billboardPolicy.point.minWorldScale    = ConfigManager::get().getOr<float>("editor", "lightBillboards.point.minWorldScale", billboardPolicy.point.minWorldScale);
    billboardPolicy.point.texturePath      = ConfigManager::get().getOr<std::string>("editor", "lightBillboards.point.texturePath", billboardPolicy.point.texturePath);
    billboardPolicy.directional.enabled          = ConfigManager::get().getOr<bool>("editor", "lightBillboards.directional.enabled", billboardPolicy.directional.enabled);
    billboardPolicy.directional.screenSizePixels = ConfigManager::get().getOr<float>("editor", "lightBillboards.directional.screenSizePixels", billboardPolicy.directional.screenSizePixels);
    billboardPolicy.directional.minWorldScale    = ConfigManager::get().getOr<float>("editor", "lightBillboards.directional.minWorldScale", billboardPolicy.directional.minWorldScale);
    billboardPolicy.directional.texturePath      = ConfigManager::get().getOr<std::string>("editor", "lightBillboards.directional.texturePath", billboardPolicy.directional.texturePath);
    // Companion boundaries are declared once, here: the spec decides whether a
    // generated companion is content or an editor gizmo, whether the editor may
    // edit it and which pack it belongs to. Consumers (render, picking,
    // inspector, packaging) ask the manager instead of inspecting components.
    auto companionManager = ya::makeShared<CompanionManager>(sys5.get());
    companionManager->declareHost<CameraComponent>(ya::makeCameraCompanionSpec(CameraCompanionPolicy{}));
    companionManager->declareHost<PointLightComponent>(ya::makePointLightCompanionSpec(billboardPolicy.point));
    companionManager->declareHost<SpotLightComponent>(ya::makeSpotLightCompanionSpec(billboardPolicy.point));
    companionManager->declareHost<DirectionalLightComponent>(ya::makeDirectionalLightCompanionSpec(billboardPolicy.directional));
    sys5->addRule(companionManager);
    sys5->addRule(ya::makeShared<MaterialRenderLinkageRule>(sys5.get()));
    sys5->setSceneManager(app.getSceneServices().getSceneManager());
    sys5->setFrameTaskSink([&app](std::function<void()> task)
    {
        app.getTaskManager().registerTickTask(std::move(task));
    });
    sys5->init();
    app._systems.emplace_back(sys5, ESystemTickGroup::Engine);
    auto sysPhysics = ya::makeShared<PhysicsSystem>();
    sysPhysics->setSceneManager(app.getSceneServices().getSceneManager());
    sysPhysics->setAppStateChangedSource(&app.onAppStateChanged);
    sysPhysics->init();
    app._systems.emplace_back(sysPhysics, ESystemTickGroup::Simulation);
    // 2D physics: a separate world (Box2D) for the top-down 2D gameplay line.
    auto sysPhysics2D = ya::makeShared<Physics2DSystem>();
    sysPhysics2D->setSceneManager(app.getSceneServices().getSceneManager());
    sysPhysics2D->setAppStateChangedSource(&app.onAppStateChanged);
    sysPhysics2D->init();
    app._systems.emplace_back(sysPhysics2D, ESystemTickGroup::Simulation);
    app._physics2D = sysPhysics2D.get();
    app._deleter.push("Systems", [&app](void*)
                      {
        for (auto& entry : app._systems) {
            entry.system->shutdown();
        }
        app._systems.clear(); });

    app.attachModules();
    app._deleter.push("Modules", [&app](void*) { app.detachModules(); });

    if (app._automationControlService) {
        // A requested control port that cannot be bound has to stop the run.
        // Continuing means an automation client connects to whoever *does* hold
        // the port: the calls land on another process while this one looks
        // healthy, which reads as the tooling randomly querying the wrong app.
        const uint16_t controlPort = app._ci.automation.controlPort;
        if (controlPort != 0 && !app._automationControlService->init(controlPort)) {
            YA_CORE_ERROR("Automation control port {} is unavailable; refusing to start without it",
                          controlPort);
            throw std::runtime_error(
                std::format("automation control port {} is already in use", controlPort));
        }
    }

    // Before any script state is built: backends project module functions then.
    // Closures capture this app the same way setServices does.
    const GameplayScriptContext scriptContext{
        .activeScene     = [&app]() -> Scene* { return app.getSceneServices().getActiveScene(); },
        .presentedPixels = [&app]() { return app.getRenderServices().getRenderResolution().toVec2(); },
        // Window logical point → view device pixels, the same map
        // App::dispatchUIInputEvent applies to pointer events, so
        // `world.screenToWorld(input:getMousePosition())` and what was drawn agree.
        .windowToViewPixels = [&app](glm::vec2 windowPoint) -> glm::vec2 {
            if (app._renderSubsystem &&
                app.renderState().hostSettings.resolutionPolicy == EHostResolutionPolicy::ExplicitStretch) {
                int winW = 0;
                int winH = 0;
                if (NativeWindowManager* nwm = app.getNativeWindowManager()) {
                    if (INativeWindow* window = nwm->getMainWindow()) {
                        window->getWindowSize(winW, winH);
                    }
                }
                const Extent2D resolution = app.renderState().hostSettings.renderResolution;
                if (winW > 0 && winH > 0 && resolution.width > 0 && resolution.height > 0) {
                    return {windowPoint.x * static_cast<float>(resolution.width) / static_cast<float>(winW),
                            windowPoint.y * static_cast<float>(resolution.height) / static_cast<float>(winH)};
                }
                return windowPoint;
            }
            if (app._renderSubsystem) {
                const auto mapped = mapWindowPointToViewPixels(windowPoint,
                                                               app.renderState().hostSettings.logicalViewport,
                                                               app.renderState().hostSettings.pixelDensity);
                if (mapped) {
                    return *mapped;
                }
            }
            return windowPoint;
        },
        // The inverse: view device pixels → window logical points. UI
        // anchoring (Menu.openAtPixel) consumes window points.
        .viewPixelsToWindow = [&app](glm::vec2 viewPixel) -> glm::vec2 {
            if (app._renderSubsystem &&
                app.renderState().hostSettings.resolutionPolicy == EHostResolutionPolicy::ExplicitStretch) {
                int winW = 0;
                int winH = 0;
                if (NativeWindowManager* nwm = app.getNativeWindowManager()) {
                    if (INativeWindow* window = nwm->getMainWindow()) {
                        window->getWindowSize(winW, winH);
                    }
                }
                const Extent2D resolution = app.renderState().hostSettings.renderResolution;
                if (winW > 0 && winH > 0 && resolution.width > 0 && resolution.height > 0) {
                    return {viewPixel.x * static_cast<float>(winW) / static_cast<float>(resolution.width),
                            viewPixel.y * static_cast<float>(winH) / static_cast<float>(resolution.height)};
                }
                return viewPixel;
            }
            if (app._renderSubsystem) {
                const float density = app.renderState().hostSettings.pixelDensity;
                if (density > 0.0f) {
                    const glm::vec2 pos = app.renderState().hostSettings.logicalViewport.pos;
                    return pos + viewPixel / density;
                }
            }
            return viewPixel;
        },
        .requestSceneTransfer = [&app](std::string path, std::string spawn, std::string actor) {
            app.getSceneServices().requestSceneTransfer(path, spawn, actor);
        },
        .saveWorld = [&app](std::string path) { return app.getSceneServices().saveWorld(path); },
        .loadWorld = [&app](std::string path) { return app.getSceneServices().requestWorldLoad(path); },
        .worldRuntime = [&app]() -> IWorldScriptRuntime* { return app._luaScriptingSystem; },
        .gameUI       = app.getGameUIHost(),
        // `render.setLook`: read-modify-write the active pipeline's
        // post-processing state. It lands on the next submission (the pipeline
        // re-reads its pending settings each frame), so a script change is
        // applied between frames and never mid-recording.
        .mutatePostProcessing = [&app](const std::function<void(PostProcessingState&)>& mutate) {
            AppRenderServices& render = app.getRenderServices();
            if (!render.hasRenderRuntime()) {
                return;
            }
            RenderPipelineSettings settings = render.getRenderPipelineSettings();
            mutate(settings.postProcessing);
            render.setRenderPipelineSettings(settings);
        },
        .audio = &AudioSystem::get(),
        .physics2D = app._physics2D,
    };
    registerGameplayScriptFunctions(scriptContext);
    // The module registry outlives this App. Pushed before the Lua deleter so
    // it runs after it (LIFO): shutdown still sees this app, then the closures
    // that captured it are dropped. Also covers a throw before the Lua deleter
    // is pushed.
    app._deleter.push("GameplayScriptContext", [](void*) { registerGameplayScriptFunctions({}); });

    app._luaScriptingSystem = createWorldScriptRuntime();
    if (!app._luaScriptingSystem) {
        YA_CORE_ERROR("No world script runtime installed; scripts will not run");
    }
    else {
        app._luaScriptingSystem->setServices({
            .input           = &app.getInputManager(),
            .isMouseCaptured = [&app]() { return app.getInputRouter().isMouseCaptured(); },
            .elapsedSeconds  = [&app]() { return static_cast<double>(app.getElapsedTimeMS()) / 1000.0; },
            .frameIndex      = [&app]() { return app.getHostTick(); },
            .activeScene     = [&app]() -> Scene* { return app.getSceneServices().getActiveScene(); },
        });
        app._luaScriptingSystem->init();
        if (GameUIHost* gameUI = app.getGameUIHost()) {
            bindGameplayLua(*app._luaScriptingSystem, *gameUI, scriptContext);
        }
        app._deleter.push("LuaScriptingSystem", [&app](void*) {
            // Widget scripts and Lua click listeners live in this Lua state; the
            // UI host outlives it.
            if (GameUIHost* gameUI = app.getGameUIHost()) {
                gameUI->setBehaviorRuntime(nullptr);
            }
            app._luaScriptingSystem->shutdown();
            delete app._luaScriptingSystem;
            app._luaScriptingSystem = nullptr;
        });
    }

    RayCastMousePickingSystem::setAppStateProvider([]() {
        return App::get() ? App::get()->getAppState() : AppState::Stopped;
    });

    // Engine-level JS scripting: the ScriptApiRegistry is the single capability
    // catalog shared by JS scripts and the automation RPC. Providers wire the
    // registry to this app's scene services.
    {
        auto& api = ScriptApiRegistry::get();
        api.setActiveSceneProvider([&app]() -> Scene* { return app.getSceneServices().getActiveScene(); });
        api.setSaveSceneFn([&app](const std::string& path, Scene& scene) -> bool
                           { return app._sceneManager->serializeToFile(path, &scene); });
        // scene.load keeps the caller's run mode. Editor open-scene goes
        // through AppSceneServices::loadScene and stays stopped.
        api.setLoadSceneFn([&app](const std::string& path) -> bool { return app.loadSceneKeepingRunMode(path); });

        // The app layer owns the script API catalog (scene/entity/component
        // authoring + asset APIs); JSScriptingSystem only binds the registry.
        registerCoreScriptApis(api);
        registerAssetScriptApis(api);
    }
    app._jsScriptingSystem = new JSScriptingSystem();
    app._jsScriptingSystem->init();
    app._deleter.push("JSScriptingSystem", [&app](void*)
                      {
        app._jsScriptingSystem->shutdown();
        delete app._jsScriptingSystem;
        app._jsScriptingSystem = nullptr; });

    {
        YA_PROFILE_SCOPE_LOG("Inheritance Init");
        app.onInit(app._ci);
    }

    {
        YA_PROFILE_SCOPE_LOG("Post Init");
        app.onPostInit();
    }

    const std::string startupScenePath = resolveStartupScenePath(app._ci);
    if (!startupScenePath.empty()) {
        const bool bLoadedStartupScene = app.loadSceneInternal(startupScenePath);
        if (!bLoadedStartupScene) {
            app.failStartup(std::format("startup scene '{}' did not load; refusing to run an empty scene",
                                        startupScenePath));
        }
        else if (!app._ci.bEditor && app._appState == AppState::Stopped) {
            app.startRuntime();
        }
    }

}

void App::handleSystemSignals()
{
#if !defined(_WIN32)
    auto handler = [](int signal) {
        if (!App::_instance) {
            return;
        }
        YA_CORE_INFO("Received signal: {}", signal);

        switch (signal) {
        case SIGINT:
        case SIGTERM:
        {
            App::_instance->requestQuit();
        } break;
        default:
            break;
        }
    };

    std::signal(SIGINT, handler);
    std::signal(SIGTERM, handler);
    // A signal that kills without a diagnostic (SIGSEGV and friends) prints its stack before re-raising, so a
    // headless run's log carries the faulting call chain instead of only "exit=139".
    installFatalSignalHandler();
#else
    SetConsoleCtrlHandler(
        [](DWORD dwCtrlType) -> BOOL {
            switch (dwCtrlType) {
            case CTRL_C_EVENT:
            case CTRL_BREAK_EVENT:
                YA_CORE_INFO("Received Ctrl+C, requesting graceful shutdown...");
                if (App::_instance) {
                    App::_instance->requestQuit();
                }
                return true;
            case CTRL_CLOSE_EVENT:
            case CTRL_LOGOFF_EVENT:
            case CTRL_SHUTDOWN_EVENT:
                YA_CORE_INFO("Received system shutdown event");
                if (App::_instance) {
                    App::_instance->requestQuit();
                }
                return true;
            };

            return FALSE;
        },
        TRUE);
#endif
}

void App::onInit(const AppDesc& ci)
{
    App& app = *this;
    (void)ci;
    // Forward font atlas textures produced by the GUI framework into the
    // engine's asset registry (dependency inversion: the GUI stays decoupled
    // from AssetManager; the host wires the two together).
    FontManager::setFontAtlasTextureSink(
        [](const FName& fontName, uint32_t fontSize, const std::shared_ptr<Texture>& atlasTexture) {
            AssetManager::get()->registerTexture(std::format("FontAtlas_{}:{}", fontName.toString(), fontSize),
                                                 atlasTexture);
        });
    // The UI face is a user CHOICE (utility setting), resolved once here and
    // built through the same catalog entry point the GUI host uses - otherwise
    // the runtime and the host can disagree about which face is "the default".
    // CJK comes from a registered fallback, never from the primary: a machine's
    // system CJK font would otherwise impose that machine's Latin design.
    auto* render = app.getRenderServices().getRender();
    YA_CORE_ASSERT(render, "App::onInit requires a render backend");
    if (!ui_font_settings::apply(*render)) {
        // Keep the shell readable rather than aborting: the last-resort bundled
        // monospace is a usable face, just not the preferred one.
        YA_CORE_WARN("App::onInit: configured UI font face is unavailable; falling back to bundled monospace");
        FontManager::get()->loadUiFontStack(*render, "jetbrains-mono", DEFAULT_RUNTIME_FONT_SIZE);
    }

}

void App::onPostInit()
{
    const std::string faceTexturePath = engineContentSpelling("TestTextures/face.png");
    const std::string uv1TexturePath  = engineContentSpelling("TestTextures/uv1.png");

    ya::AssetManager::get()->loadTextureSync("face", faceTexturePath);
    ya::AssetManager::get()->loadTextureSync("uv1", uv1TexturePath);
}

void App::quit()
{
    App& app = *this;
    if (app._bTornDown) {
        return;
    }
    app._bTornDown = true;

    if (app._automationControlService) {
        app._automationControlService->shutdown();
    }
    TaskQueue::get().stop();
    // Workers are joined and their pending completions discarded, so nothing
    // async can still post. Drop the sink that captures this App before the
    // rest of teardown; later dispatches run inline on this thread.
    AssetManager::setFrameTaskSink({});
    {
        YA_PROFILE_SCOPE_LOG("Inheritance Quit");
        app.onQuit();
    }

    const bool bHadSceneBeforeUnload = app._sceneManager && app._sceneManager->hasScene();
    if (app._luaScriptingSystem) {
        app._luaScriptingSystem->onStop();
    }
    (void)app.unloadSceneInternal();

    if (!bHadSceneBeforeUnload) {
        if (auto* render = app.getRenderServices().getRender()) {
            render->waitIdle();
        }
    }

    app._deleter.clear();

    // Release cached asset textures (large images use VMA dedicated
    // allocations) BEFORE the render backend / VMA allocator is destroyed;
    // otherwise the VkImages are freed at process exit after VMA is gone
    // ("Unfreed dedicated allocations found" assertion).
    AssetManager::get()->clearTextures();
    // Decoded derived products (glTF mesh/material/prefab subassets) hold GPU
    // buffers the same way; drop the manager's strong references while the
    // device is still alive so refs outliving teardown see no dangling device.
    AssetManager::get()->clearDerivedAssetSlots();

    // Queued offscreen jobs capture their render targets. Draining the queue here releases those
    // resources while the device is alive; the queue's own destructor would run after it and free
    // them against a destroyed backend, which aborts inside the driver.
    app.getTaskManager().cancelPending();

    // The game UI host owns the widget tree, whose texture catalog keeps a strong reference to
    // every texture a widget painted with. It belongs to the same release-before-the-backend
    // group as the asset caches above: released after it, the last owner calls into a backend
    // that no longer exists (the packaged web run reported `deleteTexture` on a dead context).
    app._gameUIHost.reset();

    if (app._renderSubsystem->runtime()) {
        // The owner destroys the coordinator before the runtime it records through.
        app._renderSubsystem->shutdown(/*bRenderAlreadyIdle=*/true);
    }
    if (app._nativeWindowManager) {
        app._nativeWindowManager->shutdown();
        app._nativeWindowManager.reset();
    }

    // A startup that threw before MaterialFactory::init() still reaches here.
    if (auto* materialFactory = MaterialFactory::get()) {
        materialFactory->destroy();
    }
    // Stop every voice before the SDL subsystems go down.
    AudioSystem::get().shutdown();
    profiling::endRuntimeSession();
    ConfigManager::get().shutdown();

    // Nothing may reach a destroyed App through the singleton: the signal
    // handlers, mouse picking and gameplay paths all read App::get(), and it used
    // to keep pointing at this object after destruction.
    if (App::_instance == &app) {
        App::_instance = nullptr;
    }
}

bool App::loadSceneInternal(const std::string& path)
{
    App& app = *this;
    if (path.empty()) {
        return false;
    }

    const bool bHasCurrentScene = app._sceneManager && app._sceneManager->hasScene();
    bool bWaitedForModeTransition = false;
    switch (app._appState) {
    case AppState::Runtime:
        app.stopRuntime();
        bWaitedForModeTransition = true;
        break;
    case AppState::Simulation:
        app.stopSimulation();
        bWaitedForModeTransition = true;
        break;
    case AppState::Stopped:
        break;
    }

    if (!bWaitedForModeTransition && bHasCurrentScene) {
        if (auto* render = app.getRenderServices().getRender()) {
            render->waitIdle();
        }
    }

    if (app._sceneManager) {
        const bool bLoaded = app._sceneManager->loadScene(resolveProjectScenePath(app, path));
        if (bLoaded) {
            // The replaced scene dropped its refs on unload, so reference-count
            // release can drop derived slots nobody else holds before the next
            // scene decodes its own. This is the explicit release point (no
            // background GC pass).
            AssetManager::get()->collectUnused();
        }
        return bLoaded;
    }
    return false;
}

bool App::loadSceneKeepingRunMode(const std::string& path)
{
    App& app = *this;
    // Captured before loadSceneInternal, which leaves play so the document
    // can be replaced. Restoring the mode is what makes a play-mode
    // scene.load init and tick scripts on the new scene.
    const AppState mode = app._appState;
    if (!app.loadSceneInternal(path)) {
        return false;
    }

    switch (mode) {
    case AppState::Runtime: {
        app.startRuntime();
        return app.isRuntimeMode();
    }
    case AppState::Simulation: {
        app.startSimulation();
        return app.isSimulationMode();
    }
    case AppState::Stopped: {
        return app.isStopped();
    }
    }
    return false;
}

bool App::unloadSceneInternal()
{
    App& app = *this;
    if (app._sceneManager && app._sceneManager->hasScene()) {
    if (auto* render = app.getRenderServices().getRender()) {
        render->waitIdle();
    }
    }

    if (app._sceneManager) {
        return app._sceneManager->unloadScene();
    }
    return false;
}

void App::handleSceneInit(Scene* scene)
{
    (void)scene;
}

void App::handleSceneDestroy(Scene* scene)
{
    App& app = *this;
    if (scene && app.getGameUIHost()) {
        app.getGameUIHost()->onSceneDeactivated(*scene);
    }

    app.notifyModulesSceneDestroyed(scene);

    if (RenderRuntime* runtime = app._renderSubsystem->runtime()) {
        runtime->resetSkyboxPool();
        runtime->resetEnvironmentLightingPool();
    }
}

void App::handleSceneActivated(Scene* scene)
{
    App& app = *this;
    if (scene && app.getGameUIHost()) {
        app.getGameUIHost()->onSceneActivated(*scene);
    }

    app.notifyModulesSceneActivated(scene);
}

void App::onEnterRuntime()
{
}

void App::startRuntime()
{
    App& app = *this;
    if (app._appState != AppState::Stopped) {
        YA_CORE_WARN("Cannot start runtime: app is not stopped");
        return;
    }

    YA_CORE_INFO("Starting runtime...");
    if (!app._sceneManager || !app._sceneManager->hasScene()) {
        YA_CORE_ERROR("Cannot start runtime without an active scene");
        return;
    }
    if (!app.notifyModulesBeforeAppStateChange(AppState::Runtime)) {
        YA_CORE_WARN("Runtime start was rejected by an app module");
        return;
    }

    const AppState previousState = app._appState;
    app._appState = AppState::Runtime;
    app.setInputMode(EInputMode::GameAndUI); // fresh session defaults
    app.onAppStateChanged.broadcast(app._appState);
    app.notifyModulesAfterAppStateChange(previousState);

    app.onEnterRuntime();
}

void App::startSimulation()
{
    App& app = *this;
    if (app._appState != AppState::Stopped) {
        YA_CORE_WARN("Cannot start simulation: app is not stopped");
        return;
    }

    YA_CORE_INFO("Starting simulation...");
    if (!app._sceneManager || !app._sceneManager->hasScene()) {
        YA_CORE_ERROR("Cannot start simulation without an active scene");
        return;
    }
    if (!app.notifyModulesBeforeAppStateChange(AppState::Simulation)) {
        YA_CORE_WARN("Simulation start was rejected by an app module");
        return;
    }

    const AppState previousState = app._appState;
    app._appState = AppState::Simulation;
    app.setInputMode(EInputMode::GameAndUI);
    app.onAppStateChanged.broadcast(app._appState);
    app.notifyModulesAfterAppStateChange(previousState);

    app.onEnterSimulation();
}

void App::stopRuntime()
{
    App& app = *this;
    if (app._appState != AppState::Runtime) {
        YA_CORE_WARN("Cannot stop: not in runtime mode");
        return;
    }

    YA_CORE_INFO("Stopping runtime");
    if (auto* render = app.getRenderServices().getRender()) {
        render->waitIdle();
    }
    if (app._luaScriptingSystem) {
        app._luaScriptingSystem->onStop();
        // A play-session exit is the one thing that wipes `Persist`; scene
        // transfers keep it (rpg R3).
        app._luaScriptingSystem->resetPersistentState();
    }
    if (!app.notifyModulesBeforeAppStateChange(AppState::Stopped)) {
        YA_CORE_WARN("Runtime stop was rejected by an app module");
        return;
    }
    const AppState previousState = app._appState;
    app._appState = AppState::Stopped;
    app.onAppStateChanged.broadcast(app._appState);
    // Play leaves widget state behind (texts, visibility, scripts that ran);
    // editing and the next play start again from the authored documents.
    if (GameUIHost* gameUI = app.getGameUIHost()) {
        gameUI->reloadMountedSceneUI();
    }
    app.getSceneServices().refreshActiveSceneDerivedState();
    app.notifyModulesAfterAppStateChange(previousState);
}

void App::stopSimulation()
{
    App& app = *this;
    if (app._appState != AppState::Simulation) {
        YA_CORE_WARN("Cannot stop: not in simulation mode");
        return;
    }

    YA_CORE_INFO("Stopping simulation");
    if (auto* render = app.getRenderServices().getRender()) {
        render->waitIdle();
    }
    if (app._luaScriptingSystem) {
        app._luaScriptingSystem->onStop();
        // Same contract as stopRuntime: leaving play wipes `Persist` (rpg R3).
        app._luaScriptingSystem->resetPersistentState();
    }
    if (!app.notifyModulesBeforeAppStateChange(AppState::Stopped)) {
        YA_CORE_WARN("Simulation stop was rejected by an app module");
        return;
    }
    const AppState previousState = app._appState;
    app._appState = AppState::Stopped;
    app.onAppStateChanged.broadcast(app._appState);
    // Play leaves widget state behind (texts, visibility, scripts that ran);
    // editing and the next play start again from the authored documents.
    if (GameUIHost* gameUI = app.getGameUIHost()) {
        gameUI->reloadMountedSceneUI();
    }
    app.getSceneServices().refreshActiveSceneDerivedState();
    app.notifyModulesAfterAppStateChange(previousState);

    app.onExitSimulation();
}

} // namespace ya

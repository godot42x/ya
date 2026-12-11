#pragma once

#include "Core/Api.h"
#include "Core/Base.h"
#include "Core/Delegate.h"
#include "Core/Input/InputManager.h"
#include "Core/Input/InputMode.h"
#include "GameRuntime/InputRouter.h"
#include "Core/MessageBus.h"
#include "App/Module/Module.h"
#include "Core/System/System.h"
#include "GameRuntime/AppOptions.h"
#include "GameRuntime/AppRenderServices.h"
#include "GameRuntime/AppRenderSubsystem.h"
#include "Render3D/Common/RenderRuntimeHostServices.h"
#include "RHI/NativeWindow.h"
#include "Render3D/Common/FrameRecordExtensions.h"
#include "GameRuntime/AppSceneServices.h"
#include "GameRuntime/GUI/GameUI/GameUIHost.h"
#include "GUI/Host/GUIWindowChrome.h"
#include "Core/Common/AppState.h"
#include "GameRuntime/AppTaskManager.h"
#include "GameRuntime/Lifecycle/AppAutomation.h"
#include "GameRuntime/Render/RuntimeGameViewProducer.h"
#include "RHI/Core/PresentFrame.h"

#include <chrono>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ya
{

// Default clear values. Exposed through accessor functions rather than extern
// data symbols: a dllexport data symbol cannot be imported from another DLL
// (the module export macro propagates into every consumer), whereas function
// symbols resolve cleanly through the import library.
YA_GAME_RUNTIME_API ClearValue& getColorClearValue();
YA_GAME_RUNTIME_API ClearValue& getDepthClearValue();

struct Scene;
enum class EWidgetRouteResult : uint8_t;
struct SceneManager;
struct UIDocumentStore;
struct Entity;
class CommandBuffer;
struct IRenderSurfaceContext;
struct IWorldScriptRuntime;
struct JSScriptingSystem;
struct Physics2DSystem;
struct FProjectDescriptor;
struct AppRenderState;
struct FFrameSubmission;
class NativeWindowManager;
struct GameplayResourceBinding;
struct EnvironmentLightingProcessor;
class TerrainProcessor;
class GameRuntimeTickOrchestrator;
class AppModuleTestAccess;
class AppAutomationControlService;
class InputRouter;
class BenchmarkRun;

/// Which part of the logic tick a host system belongs to. Game pause is a host
/// decision, so the host states it where it registers the system; framework
/// systems do not know the game can pause.
enum class ESystemTickGroup : uint8_t
{
    /// Keeps the engine consistent (asset instancing, transforms, render
    /// linkage). Runs while the game is paused, so editing a paused game works.
    Engine,
    /// Advances the game world (physics, animation). Stops while paused.
    Simulation,
};

/// No default group: a new system has to say which side of pause it is on.
struct FRegisteredSystem
{
    FRegisteredSystem(stdptr<ISystem> inSystem, ESystemTickGroup inGroup)
        : system(std::move(inSystem)), group(inGroup) {}

    stdptr<ISystem>  system;
    ESystemTickGroup group;
};

struct YA_GAME_RUNTIME_API App : public IRenderRuntimeHostServices,
                                 public IFrameRecordExtensions
{
    friend class GameRuntimeTickOrchestrator;
    /// The frame render context owns one product frame's whole render order and
    /// reads the app's arrangement (producers, scene manager, UI host, render
    /// services) off it -- the same access the orchestrator's steps had.
    friend class AppRenderCoordinator;
    friend class AppModuleTestAccess;
    friend class AppSceneServices;
    friend class InputRouter;

  private:
    static App* _instance;

    /// Set by quit(). App teardown is one ordered path: the implicit member
    /// destruction order is not a valid order for a live device plus the native
    /// windows it created surfaces from, and the teardown stack has to run while
    /// those members are still alive.
    bool _bTornDown = false;

    Deleter _deleter;

    SceneManager*                   _sceneManager = nullptr;
    std::unique_ptr<NativeWindowManager> _nativeWindowManager;
    /// The app's render subsystem: owner of the render state, the current
    /// render implementation and the frame coordinator.
    std::unique_ptr<AppRenderSubsystem> _renderSubsystem;
    /// The game's world viewport declaration (see RuntimeGameViewProducer).
    RuntimeGameViewProducer                      _gameViewProducer;
    AppRenderServices                            _renderServices;
    AppSceneServices                             _sceneServices;
    std::unique_ptr<AppAutomationControlService> _automationControlService;
    /// Present only for a `--benchmark` game run.
    std::unique_ptr<BenchmarkRun> _benchmark;
    /// Game UI presentation adapter: owns the live WidgetTree of the current
    /// game presentation area and resolves scenes/input/frames to it.
    std::unique_ptr<GameUIHost> _gameUIHost;
    /// Game UI document table (SceneWidgetEntry::documentPath -> live
    /// UIDocument). The app owns it so the editor designer, the inspector and
    /// the runtime host resolve the same instance.
    std::unique_ptr<UIDocumentStore> _uiDocuments;

    bool bRunning = true;

    using clock_t      = std::chrono::steady_clock;
    using time_point_t = clock_t::time_point;
    time_point_t _lastTime;
    time_point_t _startTime;

    static uint32_t _hostTick;
    /// Outstanding game-pause requests (pushGamePause / popGamePause).
    uint32_t        _gamePauseDepth = 0;
    /// The Escape press was consumed by onCancel, so its release does not
    /// fall through to quit / stop-play.
    bool            _bEscapeCancelLatched = false;
    /// Main present surface unpresentable (minimize). Not a process pause:
    /// logic still ticks; coordinator skips GPU when `begin` returns -1.
    bool            _bMinimized = false;

    AppDesc   _ci;
    AppState  _appState   = AppState::Stopped;
    /// Non-zero once a startup step refused to continue; run() hands it to the process.
    int _startupExitCode = 0;
    /// Play is still running, but the editor has taken the viewport back.
    /// The game view then declares nothing; the editor camera is the picture.
    bool      _bGameplayViewportYielded = false;

    InputManager inputManager;
    GameInputNode gameInputNode;
    InputRouter  inputRouter;
    TaskManager  taskManager;

    EInputMode                _inputMode = EInputMode::GameAndUI;
    std::vector<EInputMode>   _inputModeStack;
    glm::vec2 _lastMousePos = {0, 0};

    std::vector<FRegisteredSystem> _systems;

    struct FModuleSlot
    {
        std::unique_ptr<IModule> owned;
        IModule*                 module = nullptr;
    };

    std::vector<FModuleSlot> _modules;
    bool                     _modulesAttached = false;

    IWorldScriptRuntime* _luaScriptingSystem = nullptr;
    JSScriptingSystem*  _jsScriptingSystem  = nullptr;
    /// The 2D physics system, for the gameplay `physics2D.*` script surface.
    /// Owned by `_systems`; this is a non-owning handle.
    Physics2DSystem* _physics2D = nullptr;

  public:
    App();
    App(const App&)            = delete;
    App& operator=(const App&) = delete;
    App(App&&)                 = delete;
    App& operator=(App&&)      = delete;
    /// Destruction runs the same teardown as quit(): an App that entered init()
    /// owns a device, native windows and a teardown stack, and letting unord-
    /// ered member destruction handle those is what turns a failed startup into
    /// a crash instead of an exit code.
    virtual ~App();

    void init(AppDesc ci);
    int  run();

    [[nodiscard]] int startupExitCode() const { return _startupExitCode; }
    void quit();

    template <typename T>
    int dispatchEvent(const T& event)
    {
        if (0 == onEvent(event)) {
            MessageBus::get()->publish(event);
        }
        return 0;
    }
    /// Runtime-typed bridge used by AppKernel event sources. SDL/script event
    /// pumps erase the concrete C++ event type, so publish through the event's
    /// dynamic type rather than instantiating MessageBus::publish<Event>.
    int dispatchEvent(const Event& event)
    {
        if (0 == onEvent(event)) {
            MessageBus::get()->publishEvent(event);
        }
        return 0;
    }

    void addModule(std::unique_ptr<IModule> module);
    void addModule(IModule& module);

    /// Register/unregister a view owner. Producers are owned by whoever shows
    /// the viewport (the runtime owns the game view, a module owns its own), so
    /// the App only keeps the list it collects from each tick.
    void addSceneViewProducer(ISceneViewProducer& producer);
    void removeSceneViewProducer(ISceneViewProducer& producer);

    /// The run cannot start: record why, so the process exit code carries the failure instead of the
    /// run continuing on a scene nobody asked for.
    void failStartup(std::string_view reason);

    void requestQuit()
    {
        if (AppAutomation::shouldDeferQuit(*this)) {
            return;
        }
        if (isRuntimeMode()) {
            stopRuntime();
        }
        else if (isSimulationMode()) {
            stopSimulation();
        }
        bRunning = false;
    }

    virtual void onInit(const AppDesc& ci);
    virtual void onPostInit();
    virtual void onQuit() {}

    virtual int  onEvent(const Event& event);

    // Defined in App.cpp. Kept out of the header so consumers resolve the
    // singleton through the DLL import thunk instead of inlining a direct
    // read of the static data members `_instance`/`_hostTick` (a dllexport
    // data symbol cannot be imported from another DLL and would fail LNK2001).
    static App* get();
    [[nodiscard]] static uint32_t currentHostTick();

    [[nodiscard]] AppRenderServices&       getRenderServices() { return _renderServices; }
    [[nodiscard]] const AppRenderServices& getRenderServices() const { return _renderServices; }

    /// The host's render settings and registrations, owned by the render
    /// subsystem. Settings and registrations only: no View arrangement (the
    /// coordinator's) and no render object lifetime (the subsystem's).
    [[nodiscard]] AppRenderState&       renderState();
    [[nodiscard]] const AppRenderState& renderState() const;
    [[nodiscard]] AppSceneServices&        getSceneServices() { return _sceneServices; }
    [[nodiscard]] const AppSceneServices&  getSceneServices() const { return _sceneServices; }
    /// The game's world viewport. Its `viewSize` / `screenToWorld` /
    /// `worldToScreen` are the script `world` module's view surface, so C++
    /// reaches it here instead of through a script context.
    [[nodiscard]] RuntimeGameViewProducer& getGameViewProducer() { return _gameViewProducer; }
    [[nodiscard]] GameUIHost*                        getGameUIHost() { return _gameUIHost.get(); }
    [[nodiscard]] UIDocumentStore*                   getUIDocumentStore() { return _uiDocuments.get(); }
    [[nodiscard]] JSScriptingSystem*                  getJSScriptingSystem() const { return _jsScriptingSystem; }

    /// The native window service. Read-only access for consumers that need
    /// the window frame (pointer warping, chrome queries).
    [[nodiscard]] NativeWindowManager*               getNativeWindowManager() { return _nativeWindowManager.get(); }
    [[nodiscard]] const NativeWindowManager*         getNativeWindowManager() const { return _nativeWindowManager.get(); }

    [[nodiscard]] const AppDesc&                 getDesc() const { return _ci; }
    [[nodiscard]] BenchmarkRun*                  getBenchmarkRun() const { return _benchmark.get(); }
    /// Chrome policy of the App-owned main window. The framework default is
    /// standard OS decorations; the editor form of the App opts into the
    /// transparent title bar (Hybrid) so its chrome can draw the title band.
    [[nodiscard]] EWindowChromeMode              mainWindowChromeMode() const
    {
        return _ci.bEditor ? EWindowChromeMode::Hybrid : EWindowChromeMode::Native;
    }
    [[nodiscard]] EnvironmentLightingProcessor*  getEnvironmentLightingProcessor() const;
    [[nodiscard]] TerrainProcessor*              getTerrainProcessor() const;

    // Window policy helper: the app owns window creation (visibility, chrome,
    // icon) and hands the finished window to the renderer, which binds a
    // startup surface to it. Not part of IRenderRuntimeHostServices -- asking
    // the host for a window is not a render service.
    INativeWindow* getOrCreateMainNativeWindow(WindowCreateInfo ci);

    // === IRenderRuntimeHostServices implementation ===
    ShadowSettings*                        getShadowSettings() override;
    const AppAutomationShadowOverrides*  getAutomationShadowOverrides() const override;
    OffscreenJobQueueService getOffscreenJobQueueService() override;
    [[nodiscard]] InputManager&                  getInputManager() { return inputManager; }
    [[nodiscard]] const InputManager&            getInputManager() const { return inputManager; }
    /// Gameplay key state. The editor does not write this; it forwards an event
    /// here only while Play owns the viewport.
    void writeGameplayInput(const Event& event);
    [[nodiscard]] InputRouter&                   getInputRouter() { return inputRouter; }
    [[nodiscard]] const InputRouter&             getInputRouter() const { return inputRouter; }
    [[nodiscard]] TaskManager&                   getTaskManager() { return taskManager; }
    [[nodiscard]] const TaskManager&             getTaskManager() const { return taskManager; }

    // Defined in App.cpp (see the data-symbol note on get()/currentHostTick()).
    [[nodiscard]] uint32_t                getHostTick() const;
    [[nodiscard]] uint64_t                getElapsedTimeMS() const;

    [[nodiscard]] AppState getAppState() const { return _appState; }
    [[nodiscard]] bool     isRunning() const { return bRunning; }
    [[nodiscard]] bool     isStopped() const override { return _appState == AppState::Stopped; }
    [[nodiscard]] bool     isSimulationMode() const { return _appState == AppState::Simulation; }
    [[nodiscard]] bool     isRuntimeMode() const { return _appState == AppState::Runtime; }
    /// Detach: the session keeps simulating, and the editor camera owns the panel.
    void                   setGameplayViewportYielded(bool yielded) { _bGameplayViewportYielded = yielded; }
    [[nodiscard]] bool     isGameplayViewportYielded() const { return _bGameplayViewportYielded; }

    /// Broadcast after every app mode transition (Runtime / Simulation / Stopped).
    MulticastDelegate<void(AppState)> onAppStateChanged;
    /// Game time is stopped: Simulation systems and world scripts skip their
    /// tick. Engine systems, modules, UI logic and input state keep running.
    [[nodiscard]] bool     isPaused() const { return _gamePauseDepth > 0; }
    /// Counted, so independent owners (a pause menu, an editor pause) compose:
    /// the game resumes when every push has been popped.
    void                   pushGamePause();
    void                   popGamePause();
    /// Escape goes to the topmost visible entry's `onCancel`, then world
    /// scripts. A true return consumed it. Any other event is consumed while
    /// a visible modal entry exists, so gameplay does not see it.
    [[nodiscard]] bool blocksGameplayInput(const Event& event);
    /// `onKey(key, pressed, repeat)` on loaded world scripts, in execution
    /// order. True when one returns true. Missing function is not a consumer.
    [[nodiscard]] bool dispatchWorldKey(const Event& event);

    // === Input mode (game / UI routing + cursor baseline) ===
    [[nodiscard]] EInputMode getInputMode() const { return _inputMode; }
    /// Hard-set the input mode and clear the mode stack.
    void setInputMode(EInputMode mode);
    /// Push a mode (e.g. open a pause menu with UIOnly); pop restores the
    /// previous mode, so "forgot to restore" bugs cannot happen.
    void pushInputMode(EInputMode mode);
    void popInputMode();
    /// Window logical point → presented View device pixels: the one pointer map
    /// the game UI and `world.screenToWorld` share. ExplicitStretch maps the
    /// whole window onto the render resolution; FollowWindow and Hold map
    /// through the logical viewport and pixel density. Empty when the point is
    /// outside that view (or there is no renderer).
    [[nodiscard]] std::optional<glm::vec2> windowPointToViewPixels(glm::vec2 windowPoint);

    /// Dispatch the event to the Game UI WidgetTree (GameUIHost) under the
    /// current mode. Returns NotHandled when UI is disabled / nothing hit.
    [[nodiscard]] EWidgetRouteResult dispatchUIInputEvent(const Event& event);

    void startRuntime();
    void startSimulation();
    void stopRuntime();
    void stopSimulation();
    bool openProject(const FProjectDescriptor& descriptor);

    [[nodiscard]] void* queryModuleInterface(FInterfaceId interfaceId) const;
    template <typename T>
    [[nodiscard]] T* queryModuleInterface(FInterfaceId interfaceId) const
    {
        return static_cast<T*>(queryModuleInterface(interfaceId));
    }

    /// What ONE surface shows before the host's own display passes: a View's
    /// display image (true), or nothing but the pass clear (false) because a
    /// module fills that surface itself. Asked per window: a host that presents
    /// several windows gets one answer per window, and no surface's answer
    /// stands for the others.
    ///
    /// Not a question about AppState. The editor's Play runs the game in
    /// Runtime mode and still draws its chrome across the whole window, so
    /// "runtime" does not mean "the window is the game's view". The module that
    /// owns the surface is what decides; see
    /// `IRuntimeModule::fillsSurface`.
    [[nodiscard]] bool presentsViewDisplayImage(const IRenderSurfaceContext& surface) const;

    glm::vec2 getLastMousePos() const { return _lastMousePos; }

    /// FollowWindow: render resolution becomes the main window's drawable
    /// pixels, and the logical viewport is the window's point size. Hold
    /// (the editor panel) leaves the resolution alone.
    void adoptMainWindowDrawable();

  protected:
    virtual void onEnterRuntime();
    virtual void onEnterSimulation() {}
    virtual void onExitSimulation() {}
    virtual void onSimulationPaused() {}
    virtual void onSimulationResumed() {}

  private:
    void handleSystemSignals();
    [[nodiscard]] static std::string resolveStartupScenePath(const AppDesc& appDesc);
    /// Replace the active scene and leave play. Editor open-scene and project
    /// open use this, so the session stays stopped afterwards.
    [[nodiscard]] bool loadSceneInternal(const std::string& path);
    /// `scene.load`: replace the scene, then return to the run mode from
    /// before the call. Play restarts (scripts init and tick); edit stays
    /// stopped. Not the editor's open-scene command.
    [[nodiscard]] bool loadSceneKeepingRunMode(const std::string& path);
    [[nodiscard]] bool unloadSceneInternal();
    void handleSceneInit(Scene* scene);
    void handleSceneDestroy(Scene* scene);
    void handleSceneActivated(Scene* scene);
    bool handleWindowResized(const WindowResizeEvent& event);
    void handleMouseMoved(const MouseMoveEvent& event);
    [[nodiscard]] AppAutomationControlService* getAutomationControlService() { return _automationControlService.get(); }
    [[nodiscard]] const AppAutomationControlService* getAutomationControlService() const { return _automationControlService.get(); }
    void attachModules();
    void detachModules();
    void configureModules();
    void applyProjectDescriptor(const FProjectDescriptor& descriptor);
    [[nodiscard]] bool dispatchModuleEvent(const Event& event);
    [[nodiscard]] bool dispatchInputFallbackEvent(const Event& event);
    void bindGameUIPause(GameUIHost& host);
    void tickModules(float dt);
    void prepareModulesForRender(float dt);
    /// IFrameRecordExtensions: the host's contribution to the renderer's record
    /// order. Each stage loops the attached runtime modules, which is where the
    /// editor records its chrome and overlays; capture is automation's.
    void recordViewCompose(CommandBuffer& cmdBuf, float deltaTime) override;
    void recordBeforeDisplayExtensions(CommandBuffer& cmdBuf, float deltaTime) override;
    void recordDisplayExtensions(CommandBuffer& cmdBuf, float deltaTime) override;
    [[nodiscard]] bool appendDisplayCapture(RenderGraph& graph,
                                            RGTextureHandle presentationOutput,
                                            Extent2D presentationExtent,
                                            uint32_t presentationImageIndex) override;
    /// The windows this frame presents through, declared before the frame
    /// acquires anything: whatever the modules present, appended to the caller's
    /// list (which already holds the host surface). The application then
    /// acquires, records and presents every one of them itself.
    void collectModuleSurfaces(std::vector<FPresentableSurface>& out);
    /// Record one module's content for one of those windows, into a command
    /// buffer the caller owns and submits. Null when no module has content for
    /// that window -- a window's content has one owner, which is what keeps one
    /// command buffer per window honest.
    [[nodiscard]] CommandBuffer* recordModuleSurfaceContent(float dt,
                                                             const FPresentableSurface& surface,
                                                             int32_t imageIndex);
    [[nodiscard]] bool notifyModulesBeforeAppStateChange(AppState nextState);
    void notifyModulesAfterAppStateChange(AppState previousState);
    void notifyModulesSceneActivated(Scene* scene);
    void notifyModulesSceneDestroyed(Scene* scene);
};

} // namespace ya

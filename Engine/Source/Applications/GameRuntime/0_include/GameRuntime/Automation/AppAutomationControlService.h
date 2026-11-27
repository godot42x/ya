#pragma once

#include "Graph/RenderGraph.h"
#include "App/Control/AutomationControlServer.h"
#include "App/Control/AutomationMethodRegistry.h"
#include "GameRuntime/AppOptions.h"
#include "GameRuntime/Automation/AppScreenshotCapture.h"

#include <memory>
#include <optional>

namespace ya
{

struct App;
struct ICommandBuffer;
struct IRender;
struct RenderTexture;

class YA_GAME_RUNTIME_API AppAutomationControlService
{
  public:
    AppAutomationControlService();
    AppAutomationControlService(const AppAutomationControlService&) = delete;
    AppAutomationControlService& operator=(const AppAutomationControlService&) = delete;
    ~AppAutomationControlService();

    bool init(uint16_t port);
    void shutdown();

    [[nodiscard]] bool isEnabled() const { return _server.isEnabled(); }
    [[nodiscard]] uint16_t getPort() const { return _server.getPort(); }

    void update(App& app);
    void onTickCompleted(App& app,
                          IRender* render,
                          std::shared_ptr<RenderTexture> postprocessImage,
                          std::shared_ptr<RenderTexture> viewportImage,
                          std::shared_ptr<RenderTexture> presentationImage,
                          uint64_t hostTick);
    bool appendPresentationCapture(uint64_t hostTick,
                                   RenderGraph&    graph,
                                   RGTextureHandle presentationOutput,
                                   Extent2D        presentationExtent);

  private:
    /// One named render target asked for over the automation port. Deferred by
    /// two ticks on purpose: the debug targets are only resolved on frames that
    /// requested them, so the image does not exist yet when the call arrives.
    struct TargetCaptureRequest
    {
        AppAutomationControlServer::RequestPtr waiter;
        std::string                            name;
        std::string                            outputPath;
        int                                    framesToWait = 2;
    };

    struct ScreenshotRequest
    {
        AppAutomationControlServer::RequestPtr waiter;
        std::string                            outputPath;
        EAutomationScreenshotTarget            target = EAutomationScreenshotTarget::Viewport;
        uint64_t                               earliestTick = 0;
        AppScreenshotCaptureState              state;
    };

    std::optional<TargetCaptureRequest> _pendingTargetCapture;

    /// The method table is bound on the first update: handlers are this
    /// service's verbs over the App instance that owns it (its address is
    /// stable for the process lifetime).
    void bindMethods(App& app);
    void handlePing(const AppAutomationControlServer::RequestPtr& call);
    void handleGetPointLightPos(App& app, const AppAutomationControlServer::RequestPtr& call);
    void handleGetDirectionalLightInfo(App& app, const AppAutomationControlServer::RequestPtr& call);
    void handleSetRenderPipeline(App& app, const AppAutomationControlServer::RequestPtr& call);
    void handleSetShadowSettings(App& app, const AppAutomationControlServer::RequestPtr& call);
    void handleSetRenderSetting(App& app, const AppAutomationControlServer::RequestPtr& call);
    void handleSetAppState(App& app, const AppAutomationControlServer::RequestPtr& call);
    void handleSetEditorCamera(App& app, const AppAutomationControlServer::RequestPtr& call);
    void handleSelectEntity(App& app, const AppAutomationControlServer::RequestPtr& call);
    void handleCaptureScreenshot(App& app, const AppAutomationControlServer::RequestPtr& call);
    void handleCaptureRenderTarget(App& app, const AppAutomationControlServer::RequestPtr& call);
    void finishTargetCapture(App& app, IRender* render);
    void handleQuit(App& app, const AppAutomationControlServer::RequestPtr& call);
    void handleGetWorldViewState(App& app, const AppAutomationControlServer::RequestPtr& call);
    void handleListOverlaySprites(App& app, const AppAutomationControlServer::RequestPtr& call);
    void handleListBillboardComponents(App& app, const AppAutomationControlServer::RequestPtr& call);
    void handleListSceneEntities(App& app, const AppAutomationControlServer::RequestPtr& call);
    void handleGetEntityInfo(App& app, const AppAutomationControlServer::RequestPtr& call);
    void handleFindEntitiesNear(App& app, const AppAutomationControlServer::RequestPtr& call);
    void handleCreateBillboardRegressionScene(App& app, const AppAutomationControlServer::RequestPtr& call);
    void handleCreateSprite2DRegressionScene(App& app, const AppAutomationControlServer::RequestPtr& call);
    void handleSetEditorConfigValue(App& app, const AppAutomationControlServer::RequestPtr& call);
    void handleSetEditorGizmosVisible(App& app, const AppAutomationControlServer::RequestPtr& call);
    void handleEntityRemoveComponent(App& app, const AppAutomationControlServer::RequestPtr& call);
    void handleEntitySetMeshVisible(App& app, const AppAutomationControlServer::RequestPtr& call);
    void handleEvalJS(App& app, const AppAutomationControlServer::RequestPtr& call);
    void handleInvoke(App& app, const AppAutomationControlServer::RequestPtr& call);
    void handleListCommands(App& app, const AppAutomationControlServer::RequestPtr& call);

    void completeCall(const AppAutomationControlServer::RequestPtr& call, nlohmann::json response);
    [[nodiscard]] nlohmann::json makeSuccess(const AppAutomationControlServer::Request& call,
                                             nlohmann::json result = nlohmann::json::object()) const;
    [[nodiscard]] nlohmann::json makeError(const AppAutomationControlServer::Request& call, std::string_view message) const;

    AppAutomationControlServer      _server;
    AutomationMethodRegistry        _methods;
    bool                            _bMethodsBound = false;
    std::optional<ScreenshotRequest> _pendingScreenshot;
};

} // namespace ya

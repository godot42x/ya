#include "Core/LogCensus.h"
#include "GameRuntime/Automation/AppAutomationControlService.h"

#include "GameRuntime/Automation/DebugTargetReadback.h"

#include <cctype>
#include <format>

#include "GameRuntime/App.h"
#include "ECS/Systems/JSScriptingSystem.h"
#include "GameRuntime/AppSceneServices.h"
#include "GameRuntime/Automation/EditorAutomationControl.h"
#include "Render3D/Common/DebugViewOptions.h"
#include "GameRuntime/Lifecycle/AppAutomation.h"
#include "GameRuntime/Script/CommandScene.h"
#include "Core/Scripting/ScriptApiRegistry.h"

#include "Core/Config/ConfigManager.h"

#include "Core/Log.h"
#include "Resource/Core/Material/MaterialFamilies.h"
#include "Core/Math/Geometry.h"
#include "ECS/ECSRegistry.h"

#include "ECS/Component/2D/BillboardComponent.h"
#include "Scene2D/Sprite2DComponent.h"
#include "ECS/Systems/Components/DirectionalLightComponent.h"
#include "ECS/Component/Mesh/MeshRendererComponent.h"
#include "Resource/Core/Mesh/BuiltinMeshAssets.h"
#include "ECS/Systems/Components/PointLightComponent.h"
#include "Scene3D/TransformComponent.h"
#include "ECS/Systems/Components/CameraComponent.h"
#include "Render/Adapters/Companion/CompanionManager.h"

#include "Render3D/RenderRuntime.h"
#include "Scene/Core/Scene.h"
#include "Scene/Runtime/SceneManager.h"

#include <cmath>
#include <filesystem>
#include <string_view>

namespace ya
{
namespace
{

/// Debug geometry is authored the same way the editor preset builds it: a
/// built-in mesh id plus one in-place Phong slot.
bool assignBuiltinGeometry(MeshRendererComponent& renderer, EPrimitiveGeometry geometry)
{
    for (std::size_t i = 0; i < kBuiltinMeshAssets.size(); ++i) {
        if (kBuiltinMeshAssets[i].geometry != geometry) {
            continue;
        }
        renderer.mesh.setAssetId(builtinMeshIds()[i], builtinMeshHint(geometry));
        return true;
    }
    return false;
}

bool assignBuiltinCube(MeshRendererComponent& renderer)
{
    return assignBuiltinGeometry(renderer, EPrimitiveGeometry::Cube);
}

bool addPhongSlot(MeshRendererComponent& renderer)
{
    FMaterialSlot slot;
    std::string   error;
    if (!slot.inPlace.setFamily(FPhongFamilyParams::familyName, error)) {
        YA_CORE_WARN("debug mesh: cannot create default Phong material: {}", error);
        return false;
    }
    renderer.materials.push_back(std::move(slot));
    return true;
}

std::optional<glm::vec3> parseVec3Param(const nlohmann::json& value)
{
    if (value.is_array() && value.size() == 3) {
        return glm::vec3(value[0].get<float>(), value[1].get<float>(), value[2].get<float>());
    }
    if (value.is_object() && value.contains("x") && value.contains("y") && value.contains("z")) {
        return glm::vec3(value["x"].get<float>(), value["y"].get<float>(), value["z"].get<float>());
    }
    return std::nullopt;
}

std::optional<EAutomationScreenshotTarget> parseScreenshotTarget(const nlohmann::json& params)
{
    if (!params.contains("target") || params["target"].is_null()) {
        return EAutomationScreenshotTarget::Viewport;
    }

    const std::string           text   = params["target"].get<std::string>();
    EAutomationScreenshotTarget target = EAutomationScreenshotTarget::Viewport;
    if (!tryParseAutomationScreenshotTarget(text, target)) {
        return std::nullopt;
    }
    return target;
}

IEditorAutomationControl* getEditorAutomationControl(App& app)
{
    return app.queryModuleInterface<IEditorAutomationControl>(YA_EDITOR_AUTOMATION_CONTROL_INTERFACE);
}

Scene* createBillboardRegressionScene(App& app)
{
    auto* sceneManager = app.getSceneServices().getSceneManager();
    if (!sceneManager) {
        return nullptr;
    }

    auto scene = makeShared<Scene>("BillboardRegression");
    Scene* rawScene = scene.get();
    if (!sceneManager->activateScene(scene)) {
        return nullptr;
    }

    auto* cameraNode = rawScene->createNode3D("RegressionCamera");
    if (cameraNode) {
        auto* cameraEntity = cameraNode->getEntity();
        auto* transform = cameraEntity->getComponent<TransformComponent>();
        auto* camera = cameraEntity->addComponent<CameraComponent>();
        if (transform) {
            transform->setPosition(glm::vec3(0.0f, 2.5f, 8.0f));
            transform->setRotation(glm::vec3(-10.0f, 180.0f, 0.0f));
        }
        if (camera) {
            camera->bPrimary = true;
            camera->_nearClip = 0.1f;
            camera->_farClip = 200.0f;
        }
    }

    auto* pointNode = rawScene->createNode3D("RegressionPointLight");
    if (pointNode) {
        auto* entity = pointNode->getEntity();
        auto* transform = entity->getComponent<TransformComponent>();
        auto* light = entity->addComponent<PointLightComponent>();
        if (transform) {
            transform->setPosition(glm::vec3(0.0f, 1.5f, 0.0f));
            transform->setScale(glm::vec3(1.0f));
        }
        if (light) {
            light->color = glm::vec3(1.0f, 0.8f, 0.35f);
            light->intensity = 6.0f;
        }
        CompanionManager::reconcileNow(*rawScene, entity->getHandle());
    }

    auto* directionalNode = rawScene->createNode3D("RegressionDirectionalLight");
    if (directionalNode) {
        auto* entity = directionalNode->getEntity();
        auto* transform = entity->getComponent<TransformComponent>();
        auto* light = entity->addComponent<DirectionalLightComponent>();
        if (transform) {
            transform->setPosition(glm::vec3(2.0f, 3.5f, -1.0f));
            transform->setRotation(glm::vec3(-35.0f, 45.0f, 0.0f));
        }
        if (light) {
            light->_color = glm::vec3(1.0f, 0.97f, 0.8f);
            light->intensity = 3.0f;
            light->bEnable = true;
        }
        CompanionManager::reconcileNow(*rawScene, entity->getHandle());
    }

    app.getSceneServices().refreshSceneDerivedState(rawScene);
    return rawScene;
}


/// Debug-normals regression scene: one primitive under one directional light and
/// nothing else in the View.
///
/// A normal line has a length, and a length is only readable against something of
/// known size. The default HelloMaterial viewport holds a terrain, a skybox, a
/// dozen spheres and a window frame in front of the camera; a changed line length
/// there moves a few thousand scattered pixels and says nothing about whether the
/// rule is right. Here the primitive is the only geometry, so "the line spans 5% of
/// the viewport height" can be measured against the subject's own screen size.
///
/// The camera sits on +Z looking down -Z, and cameraDistance is a parameter
/// because the claim under test is that the line's screen length does not depend
/// on it.
Scene* createDebugNormalsRegressionScene(App& app, EPrimitiveGeometry geometry)
{
    auto* sceneManager = app.getSceneServices().getSceneManager();
    if (!sceneManager) {
        return nullptr;
    }

    auto   scene    = makeShared<Scene>("DebugNormalsRegression");
    Scene* rawScene = scene.get();
    if (!sceneManager->activateScene(scene)) {
        return nullptr;
    }

    auto* cameraNode = rawScene->createNode3D("RegressionCamera");
    if (cameraNode) {
        auto* entity    = cameraNode->getEntity();
        auto* transform = entity->getComponent<TransformComponent>();
        auto* camera    = entity->addComponent<CameraComponent>();
        if (transform) {
            // WorldForward is (0, 0, -1): from +Z, looking down -Z is yaw 0.
            transform->setPosition(glm::vec3(0.0f, 400.0f, 0.0f));
            transform->setRotation(glm::vec3(0.0f, 0.0f, 0.0f));
        }
        if (camera) {
            camera->bPrimary  = true;
            camera->_nearClip = 0.1f;
            camera->_farClip  = 200.0f;
        }
    }

    auto* lightNode = rawScene->createNode3D("RegressionDirectionalLight");
    if (lightNode) {
        auto* entity    = lightNode->getEntity();
        auto* transform = entity->getComponent<TransformComponent>();
        auto* light     = entity->addComponent<DirectionalLightComponent>();
        if (transform) {
            transform->setPosition(glm::vec3(400.0f, 400.0f, 400.0f));
            transform->setRotation(glm::vec3(-35.0f, 45.0f, 0.0f));
        }
        if (light) {
            light->_color    = glm::vec3(1.0f, 0.97f, 0.8f);
            light->intensity = 1.1f;
            light->bEnable   = true;
        }
        CompanionManager::reconcileNow(*rawScene, entity->getHandle());
    }

    auto* subjectNode = rawScene->createNode3D("RegressionSubject");
    if (subjectNode) {
        auto* entity    = subjectNode->getEntity();
        auto* transform = entity->getComponent<TransformComponent>();
        auto* renderer  = entity->addComponent<MeshRendererComponent>();
        if (transform) {
            transform->setPosition(glm::vec3(0.0f));
        }
        if (renderer && assignBuiltinGeometry(*renderer, geometry)) {
            addPhongSlot(*renderer);
        }
    }

    app.getSceneServices().refreshSceneDerivedState(rawScene);
    return rawScene;
}

/// Sprite regression scene: two authored sprites side by side, one of them with
/// a scene mesh in front of it, so a single camera shows both halves of the
/// sprite policy.
///
///     z = +d          camera, looking down -Z (yaw 0)
///     x = +2.5, z = 0  open sprite  (opaque, flat probe texture)
///     x = -2.5, z = -2 occluder cube (an ordinary scene mesh)
///     x = -2.5, z = -4 hidden sprite (same texture: only its silhouette shows
///                      while the cube is there)
///
/// The probe texture is a single flat colour so the smoke can count its pixels:
/// "the pass ran" is not the claim, "the sprite is visible, at world size, and
/// scene geometry hides the one behind the mesh" is. Camera distance, projection,
/// orthographic scale and the occluder are parameters because the smoke compares
/// frames taken with and without them.
Scene* createSprite2DRegressionScene(App& app, float cameraDistance, bool bOccluderVisible, bool bOrthographic, float orthoHalfHeight)
{
    auto* sceneManager = app.getSceneServices().getSceneManager();
    if (!sceneManager) {
        return nullptr;
    }

    auto   scene    = makeShared<Scene>("Sprite2DRegression");
    Scene* rawScene = scene.get();
    if (!sceneManager->activateScene(scene)) {
        return nullptr;
    }

    auto* cameraNode = rawScene->createNode3D("RegressionCamera");
    if (cameraNode) {
        auto* entity    = cameraNode->getEntity();
        auto* transform = entity->getComponent<TransformComponent>();
        auto* camera    = entity->addComponent<CameraComponent>();
        if (transform) {
            // WorldForward is (0, 0, -1): from +Z, looking down -Z is yaw 0.
            transform->setPosition(glm::vec3(0.0f, 0.0f, cameraDistance));
            transform->setRotation(glm::vec3(0.0f, 0.0f, 0.0f));
        }
        if (camera) {
            camera->bPrimary  = true;
            camera->_nearClip = 0.1f;
            camera->_farClip  = 200.0f;
            // The projection mode is authored on the ordinary camera component:
            // an orthographic game view is the same CameraComponent, not a second
            // camera type.
            if (bOrthographic) {
                camera->_projection     = ECameraProjection::Orthographic;
                camera->_orthoHalfHeight = orthoHalfHeight;
            }
        }
    }

    auto* directionalNode = rawScene->createNode3D("RegressionDirectionalLight");
    if (directionalNode) {
        auto* entity    = directionalNode->getEntity();
        auto* transform = entity->getComponent<TransformComponent>();
        auto* light     = entity->addComponent<DirectionalLightComponent>();
        if (transform) {
            transform->setPosition(glm::vec3(2.0f, 3.5f, -1.0f));
            transform->setRotation(glm::vec3(-35.0f, 45.0f, 0.0f));
        }
        if (light) {
            light->_color    = glm::vec3(1.0f, 0.97f, 0.8f);
            light->intensity = 3.0f;
            light->bEnable   = true;
        }
        CompanionManager::reconcileNow(*rawScene, entity->getHandle());
    }

    const auto addSprite = [rawScene](const std::string& name, const glm::vec3& position, int32_t layer) -> Node*
    {
        Node* node = rawScene->createNode3D(name);
        if (!node) {
            return nullptr;
        }
        auto* entity    = node->getEntity();
        auto* transform = entity->getComponent<TransformComponent>();
        auto* sprite    = entity->addComponent<Sprite2DComponent>();
        if (transform) {
            transform->setPosition(position);
        }
        if (sprite) {
            sprite->image.fromPath(engineContentSpelling("TestTextures/sprite2d_probe_64.png"));
            sprite->size  = glm::vec2(2.0f, 2.0f);
            sprite->layer = layer;
        }
        return node;
    };

    addSprite("RegressionOpenSprite", glm::vec3(2.5f, 0.0f, 0.0f), 1);
    addSprite("RegressionHiddenSprite", glm::vec3(-2.5f, 0.0f, -4.0f), 0);

    auto* occluderNode = rawScene->createNode3D("RegressionOccluder");
    if (occluderNode) {
        auto* entity    = occluderNode->getEntity();
        auto* transform = entity->getComponent<TransformComponent>();
        auto* renderer  = entity->addComponent<MeshRendererComponent>();
        if (transform) {
            transform->setPosition(glm::vec3(-2.5f, 0.0f, -2.0f));
            transform->setScale(glm::vec3(3.0f));
        }
        if (renderer && bOccluderVisible && assignBuiltinCube(*renderer)) {
            addPhongSlot(*renderer);
        }
    }

    app.getSceneServices().refreshSceneDerivedState(rawScene);
    return rawScene;
}

} // namespace

AppAutomationControlService::AppAutomationControlService() = default;

AppAutomationControlService::~AppAutomationControlService()
{
    shutdown();
}

bool AppAutomationControlService::init(uint16_t port)
{
    return _server.init(port);
}

void AppAutomationControlService::shutdown()
{
    _server.shutdown();
    if (_pendingScreenshot) {
        AppScreenshotCapture::reset(_pendingScreenshot->state);
        completeCall(_pendingScreenshot->waiter,
                     {
                         {"id", _pendingScreenshot->waiter->id},
                         {"ok", false},
                         {"error", "screenshot request canceled during shutdown"},
                     });
        _pendingScreenshot.reset();
    }
}

void AppAutomationControlService::update(App& app)
{
    if (!_bMethodsBound) {
        bindMethods(app);
        _bMethodsBound = true;
    }
    for (auto& call : _server.consumePendingRequests()) {
        _methods.dispatch(call, _server);
    }
}

void AppAutomationControlService::bindMethods(App& app)
{
    using RequestPtr = AppAutomationControlServer::RequestPtr;
    _methods.add("ping", [this](const RequestPtr& call) { handlePing(call); });
    _methods.add("set_render_pipeline", [this, &app](const RequestPtr& call) { handleSetRenderPipeline(app, call); });
    _methods.add("set_render_api", [this, &app](const RequestPtr& call) { handleSetRenderAPI(app, call); });
    _methods.add("get_render_api", [this, &app](const RequestPtr& call) { handleGetRenderAPI(app, call); });
    _methods.add("set_shadow_settings", [this, &app](const RequestPtr& call) { handleSetShadowSettings(app, call); });
    _methods.add("set_render_setting", [this, &app](const RequestPtr& call) { handleSetRenderSetting(app, call); });
    _methods.add("set_editor_camera", [this, &app](const RequestPtr& call) { handleSetEditorCamera(app, call); });
    _methods.add("select_entity", [this, &app](const RequestPtr& call) { handleSelectEntity(app, call); });
    _methods.add("capture_screenshot", [this, &app](const RequestPtr& call) { handleCaptureScreenshot(app, call); });
    _methods.add("capture_render_target", [this, &app](const RequestPtr& call) { handleCaptureRenderTarget(app, call); });
    _methods.add("quit", [this, &app](const RequestPtr& call) { handleQuit(app, call); });
    _methods.add("get_world_view_state", [this, &app](const RequestPtr& call) { handleGetWorldViewState(app, call); });
    _methods.add("create_billboard_regression_scene", [this, &app](const RequestPtr& call) { handleCreateBillboardRegressionScene(app, call); });
    _methods.add("create_sprite2d_regression_scene", [this, &app](const RequestPtr& call) { handleCreateSprite2DRegressionScene(app, call); });
    _methods.add("create_debug_normals_regression_scene", [this, &app](const RequestPtr& call) { handleCreateDebugNormalsRegressionScene(app, call); });
    _methods.add("set_editor_config_value", [this, &app](const RequestPtr& call) { handleSetEditorConfigValue(app, call); });
    _methods.add("set_debug_view_option", [this, &app](const RequestPtr& call) { handleSetDebugViewOption(app, call); });
    _methods.add("set_debug_overlay", [this, &app](const RequestPtr& call) { handleSetDebugOverlay(app, call); });
    _methods.add("set_editor_gizmos_visible", [this, &app](const RequestPtr& call) { handleSetEditorGizmosVisible(app, call); });
    _methods.add("set_editor_projection", [this, &app](const RequestPtr& call) { handleSetEditorProjection(app, call); });
    _methods.add("entity_set_mesh_visible", [this, &app](const RequestPtr& call) { handleEntitySetMeshVisible(app, call); });
    _methods.add("eval_js", [this, &app](const RequestPtr& call) { handleEvalJS(app, call); });
    _methods.add("invoke", [this, &app](const RequestPtr& call) { handleInvoke(app, call); });
    _methods.add("list_commands", [this, &app](const RequestPtr& call) { handleListCommands(app, call); });
        _methods.add("get_log_census", [this, &app](const RequestPtr& call) { handleGetLogCensus(app, call); });
}

void AppAutomationControlService::onTickCompleted(App&                         app,
                                                   IRender*                     render,
                                                   std::shared_ptr<ImageResource> postprocessImage,
                                                   std::shared_ptr<ImageResource> viewportImage,
                                                   std::shared_ptr<ImageResource> presentationImage,
                                                   uint64_t                     hostTick)
{
    // A target capture owns its own waiter and does not touch the screenshot
    // state, so it runs before that early return rather than beside it.
    finishTargetCapture(app, render);

    if (!_pendingScreenshot) {
        return;
    }

    auto& screenshot = *_pendingScreenshot;
    AppScreenshotCapture::tryFinalize(hostTick, render, screenshot.state);
    if (screenshot.state.bCompleted) {
        completeCall(screenshot.waiter,
                     makeSuccess(*screenshot.waiter,
                                 {
                                     {"path", std::filesystem::path(screenshot.outputPath).generic_string()},
                                     {"target", screenshot.target == EAutomationScreenshotTarget::Presentation ? "presentation" : "viewport"},
                                 }));
        _pendingScreenshot.reset();
        return;
    }
    if (screenshot.state.bFailed) {
        completeCall(screenshot.waiter,
                     makeError(*screenshot.waiter, "screenshot capture failed"));
        _pendingScreenshot.reset();
        return;
    }

    if (screenshot.state.pendingJob || screenshot.state.bPendingPresentationCapture || screenshot.state.bPresentationCopyRecorded) {
        return;
    }

    if (hostTick < screenshot.earliestTick) {
        return;
    }

    std::string reason;
    const auto& displayedView = app.getRenderServices().getDisplayedView();
    const RenderViewOutput* displayedViewOutput = app.getRenderServices().getDisplayedViewOutput();
    const bool bHadPresentationImage = static_cast<bool>(presentationImage);
    if (!AppScreenshotCapture::request(render,
                                       AppAutomation::buildOffscreenJobQueueService(app),
                                       std::move(postprocessImage),
                                       std::move(viewportImage),
                                       std::move(presentationImage),
                                       screenshot.state,
                                       screenshot.outputPath,
                                       screenshot.target,
                                       &reason)) {
        completeCall(screenshot.waiter,
                     makeError(*screenshot.waiter,
                               std::format("failed to enqueue screenshot request: {} (displayed view {} flight {} output {} presentation image {})",
                                           reason,
                                           displayedView.viewId,
                                           displayedView.flightSlot,
                                           displayedViewOutput ? "yes" : "none",
                                           bHadPresentationImage ? "yes" : "none")));
        _pendingScreenshot.reset();
    }
}

namespace
{

bool sameLabelIgnoringCase(const std::string& lhs, const std::string& rhs)
{
    if (lhs.size() != rhs.size()) {
        return false;
    }
    for (size_t i = 0; i < lhs.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(lhs[i])) != std::tolower(static_cast<unsigned char>(rhs[i]))) {
            return false;
        }
    }
    return true;
}

} // namespace

void AppAutomationControlService::handleCaptureRenderTarget(
    App& app, const AppAutomationControlServer::RequestPtr& call)
{
    const std::string name  = call->params.value("name", std::string{});
    const std::string path  = call->params.value("path", std::string{});
    if (name.empty() || path.empty()) {
        completeCall(call, makeError(*call, "capture_render_target requires params.name and params.path"));
        return;
    }
    if (_pendingTargetCapture) {
        completeCall(call, makeError(*call, "a render target capture is already in flight"));
        return;
    }

    // Resolving the targets is a per-frame decision (see RenderRuntime::requestDebugExports):
    // asking here makes the next two frames publish them, and only then does
    // the image a client named exist.
    auto& renderServices = app.getRenderServices();
    renderServices.requestDebugExports(renderServices.getDisplayedViewId(), true);
    _pendingTargetCapture = TargetCaptureRequest{
        .waiter = call,
        .name   = name,
        .outputPath = path,
    };
}

void AppAutomationControlService::finishTargetCapture(App& app, IRender* render)
{
    if (!_pendingTargetCapture) {
        return;
    }
    TargetCaptureRequest& request = *_pendingTargetCapture;
    if (request.framesToWait > 0) {
        --request.framesToWait;
        return;
    }
    if (render == nullptr) {
        completeCall(request.waiter, makeError(*request.waiter, "no renderer to read the target from"));
        _pendingTargetCapture.reset();
        return;
    }

    auto& renderServices = app.getRenderServices();
    const RenderViewportSnapshot snapshot =
        renderServices.buildViewportSnapshot(app.getSceneServices().getActiveScene());
    if (!snapshot.debugCatalog) {
        completeCall(request.waiter,
                     makeError(*request.waiter, "the displayed view published no debug targets this frame"));
        _pendingTargetCapture.reset();
        return;
    }

    const RenderViewportDebugCatalog& catalog = *snapshot.debugCatalog;
    for (size_t i = 0; i < catalog.slots.size(); ++i) {
        if (!sameLabelIgnoringCase(catalog.slots[i].label, request.name)) {
            continue;
        }
        if (i >= snapshot.debugImages.size() || !snapshot.debugImages[i].image) {
            completeCall(request.waiter,
                         makeError(*request.waiter, "target '" + catalog.slots[i].label + "' has no image this frame"));
            _pendingTargetCapture.reset();
            return;
        }
        std::string error;
        if (!writeImageToPng(*render, *snapshot.debugImages[i].image, catalog.slots[i].aspectFlags,
                             request.outputPath, error, catalog.slots[i].layerIndex)) {
            completeCall(request.waiter, makeError(*request.waiter, std::move(error)));
            _pendingTargetCapture.reset();
            return;
        }
        completeCall(request.waiter,
                     makeSuccess(*request.waiter,
                                 {
                                     {"path", std::filesystem::path(request.outputPath).generic_string()},
                                     {"target", catalog.slots[i].label},
                                 }));
        _pendingTargetCapture.reset();
        return;
    }

    std::string available;
    for (const auto& slot : catalog.slots) {
        if (!available.empty()) {
            available += ", ";
        }
        available += slot.label;
    }
    completeCall(request.waiter,
                 makeError(*request.waiter,
                           "no render target named '" + request.name + "'; available: " + available));
    _pendingTargetCapture.reset();
}

bool AppAutomationControlService::appendPresentationCapture(uint64_t hostTick,
                                                            RenderGraph&    graph,
                                                            RGTextureHandle presentationOutput,
                                                            Extent2D        presentationExtent,
                                                            uint32_t        presentationImageIndex)
{
    if (!_pendingScreenshot) {
        return false;
    }

    return AppScreenshotCapture::appendPresentationCapture(
        hostTick,
        _pendingScreenshot->state,
        graph,
        presentationOutput,
        presentationExtent,
        presentationImageIndex);
}

void AppAutomationControlService::handleEvalJS(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    auto* scripting = app.getJSScriptingSystem();
    if (scripting == nullptr) {
        completeCall(call, makeError(*call, "js scripting unavailable"));
        return;
    }

    const std::string source = call->params.value("source", "");
    auto              result = scripting->evalJS(source, "<rpc>");
    if (!result.ok) {
        completeCall(call, makeError(*call, result.error));
        return;
    }
    completeCall(call, makeSuccess(*call, {{"result", std::move(result.value)}}));
}

void AppAutomationControlService::handleInvoke(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    auto* scripting = app.getJSScriptingSystem();
    if (scripting == nullptr) {
        completeCall(call, makeError(*call, "js scripting unavailable"));
        return;
    }

    const std::string name = call->params.value("name", "");
    nlohmann::json args = call->params.contains("args") ? call->params["args"] : nlohmann::json::object();

    nlohmann::json result;
    std::string    error;
    if (!scripting->invoke(name, args, result, error)) {
        completeCall(call, makeError(*call, error));
        return;
    }
    completeCall(call, makeSuccess(*call, {{"result", std::move(result)}}));
}

void AppAutomationControlService::handleListCommands(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    auto* scripting = app.getJSScriptingSystem();
    if (scripting == nullptr) {
        completeCall(call, makeError(*call, "js scripting unavailable"));
        return;
    }
    completeCall(call, makeSuccess(*call, {{"commands", scripting->buildCommandList()}}));
}

void AppAutomationControlService::handlePing(const AppAutomationControlServer::RequestPtr& call)
{
    completeCall(call,
                 makeSuccess(*call,
                             {
                                 {"service", "automation-control"},
                                 {"port", _server.getPort()},
                             }));
}

void AppAutomationControlService::handleSetRenderPipeline(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    auto* device = app.getRenderServices().getRenderRuntime();
    if (!device) {
        completeCall(call, makeError(*call, "render device is unavailable"));
        return;
    }

    const auto targetText = call->params.value("target", std::string{});
    EAutomationRenderPipeline target{};
    if (!tryParseAutomationRenderPipeline(targetText, target)) {
        completeCall(call, makeError(*call, "set_render_pipeline requires target 'forward' or 'deferred'"));
        return;
    }

    const auto runtimeTarget = target == EAutomationRenderPipeline::Forward
                                  ? RenderRuntime::ERenderPipeline::Forward
                                  : RenderRuntime::ERenderPipeline::Deferred;
    device->setPendingRenderPipeline(runtimeTarget);
    completeCall(call,
                 makeSuccess(*call,
                             {
                                 {"target", target == EAutomationRenderPipeline::Forward ? "forward" : "deferred"},
                                 {"applied", device->getRenderPipeline() == runtimeTarget},
                             }));
}

void AppAutomationControlService::handleSetRenderAPI(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    auto& services = app.getRenderServices();
    if (!services.hasRenderRuntime()) {
        completeCall(call, makeError(*call, "render device is unavailable"));
        return;
    }

    const auto apiText = call->params.value("api", std::string{});
    ERenderAPI::T target = ERenderAPI::None;
    if (apiText == "vulkan") {
        target = ERenderAPI::Vulkan;
    }
    else if (apiText == "opengl" || apiText == "gl") {
        target = ERenderAPI::OpenGL;
    }
    else {
        completeCall(call, makeError(*call, "set_render_api requires api 'vulkan' or 'opengl'"));
        return;
    }

    // The answer says which of the three things happened, because only one of them means the next
    // frame runs elsewhere: staged (a change is waiting for the boundary), cancelled (the running
    // backend was named, so nothing is pending), or refused (the request cannot ever apply here, and
    // `reason` says which gate said no).
    const ERenderAPI::T active = services.getRenderAPI();
    const bool          accepted = services.requestRenderAPIChange(target);
    const ERenderAPI::T pending = services.getPendingRenderAPI();

    std::string status;
    std::string reason;
    if (!accepted) {
        status = "refused";
        if (!services.canSwitchRenderAPI(target)) {
            if (target != services.getWindowRenderAPI()) {
                reason = "the host window was created for " + std::string(ERenderAPI::getName(services.getWindowRenderAPI())) +
                         " and cannot present " + std::string(ERenderAPI::getName(target)) +
                         "; the host must rebuild the window and call setWindowRenderAPI first";
            }
            else {
                reason = std::string(ERenderAPI::getName(target)) + " is not a backend this build compiles";
            }
        }
        else {
            reason = "the request was not staged";
        }
    }
    else if (pending == ERenderAPI::None) {
        status = "cancelled";
        reason = std::string(ERenderAPI::getName(active)) + " is already the running backend";
    }
    else {
        status = "staged";
        reason = "applied at the next frame boundary, which skips that frame";
    }

    completeCall(call,
                 makeSuccess(*call,
                             {
                                 {"status", status},
                                 {"reason", reason},
                                 {"active", ERenderAPI::getName(active)},
                                 {"pending", ERenderAPI::getName(pending)},
                                 {"window", ERenderAPI::getName(services.getWindowRenderAPI())},
                             }));
}

void AppAutomationControlService::handleGetRenderAPI(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    auto& services = app.getRenderServices();
    if (!services.hasRenderRuntime()) {
        completeCall(call, makeError(*call, "render device is unavailable"));
        return;
    }
    completeCall(call,
                 makeSuccess(*call,
                             {
                                 {"active", ERenderAPI::getName(services.getRenderAPI())},
                                 {"pending", ERenderAPI::getName(services.getPendingRenderAPI())},
                                 {"window", ERenderAPI::getName(services.getWindowRenderAPI())},
                                 {"canSwitchToOpenGL", services.canSwitchRenderAPI(ERenderAPI::OpenGL)},
                                 {"canSwitchToVulkan", services.canSwitchRenderAPI(ERenderAPI::Vulkan)},
                             }));
}
void AppAutomationControlService::handleSetShadowSettings(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    auto& settings = app.getRenderServices().getShadowSettings();
    const auto setBool = [&](const char* key, bool& target) -> bool {
        if (!call->params.contains(key)) {
            return true;
        }
        if (!call->params[key].is_boolean()) {
            completeCall(call, makeError(*call, std::string("set_shadow_settings requires boolean '") + key + "'"));
            return false;
        }
        target = call->params[key].get<bool>();
        return true;
    };

    if (!setBool("pointLightEnabled", settings.pointLightEnabled) ||
        !setBool("pointLightUseIndirect", settings.pointLightUseIndirect) ||
        !setBool("pointLightIndirectCullEnabled", settings.pointLightIndirectCullEnabled) ||
        !setBool("directionalEnabled", settings.directionalEnabled)) {
        return;
    }

    completeCall(call,
                 makeSuccess(*call,
                             {
                                 {"pointLightEnabled", settings.pointLightEnabled},
                                 {"pointLightUseIndirect", settings.pointLightUseIndirect},
                                 {"pointLightIndirectCullEnabled", settings.pointLightIndirectCullEnabled},
                                 {"directionalEnabled", settings.directionalEnabled},
                             }));
}

void AppAutomationControlService::handleSetEditorCamera(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    auto* editorControl = getEditorAutomationControl(app);
    if (!editorControl) {
        completeCall(call, makeError(*call, "editor automation control is unavailable"));
        return;
    }

    bool bUpdated = false;
    if (call->params.contains("look_at") && !call->params["look_at"].is_null()) {
        const auto target = parseVec3Param(call->params["look_at"]);
        if (!target) {
            completeCall(call, makeError(*call, "set_editor_camera params.look_at must be vec3"));
            return;
        }

        const float distance     = call->params.value("distance", 4.0f);
        const float heightOffset = call->params.value("height_offset", 1.0f);
        if (!editorControl->focusEditorCameraOnWorldPoint(*target, distance, heightOffset)) {
            completeCall(call, makeError(*call, "failed to focus editor camera"));
            return;
        }
        bUpdated = true;
    }
    else if (call->params.contains("position") || call->params.contains("rotation")) {
        const auto position = parseVec3Param(call->params.value("position", nlohmann::json()));
        const auto rotation = parseVec3Param(call->params.value("rotation", nlohmann::json()));
        if (!position || !rotation) {
            completeCall(call, makeError(*call, "set_editor_camera requires params.position and params.rotation vec3, or params.look_at vec3"));
            return;
        }

        if (!editorControl->setEditorCameraTransform(*position, *rotation)) {
            completeCall(call, makeError(*call, "failed to update editor camera"));
            return;
        }
        bUpdated = true;
    }

    if (call->params.contains("fov")) {
        if (!call->params["fov"].is_number()) {
            completeCall(call, makeError(*call, "set_editor_camera params.fov must be a number"));
            return;
        }
        const float fovDegrees = call->params["fov"].get<float>();
        if (!editorControl->setEditorCameraFov(fovDegrees)) {
            completeCall(call, makeError(*call, "failed to update editor camera fov"));
            return;
        }
        bUpdated = true;
    }

    if (!bUpdated) {
        completeCall(call, makeError(*call, "set_editor_camera requires params.position and params.rotation vec3, params.look_at vec3, or params.fov"));
        return;
    }

    completeCall(call, makeSuccess(*call));
}

void AppAutomationControlService::handleSelectEntity(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    auto* editorControl = getEditorAutomationControl(app);
    if (!editorControl) {
        completeCall(call, makeError(*call, "editor automation control is unavailable"));
        return;
    }

    const bool bHasUuid = call->params.contains("uuid") && call->params["uuid"].is_number_unsigned();
    const bool bHasName = call->params.contains("name") && call->params["name"].is_string();
    if (!bHasUuid && !bHasName) {
        completeCall(call, makeError(*call, "select_entity requires params.uuid (unsigned) or params.name (string)"));
        return;
    }

    const uint64_t  uuid = bHasUuid ? call->params["uuid"].get<uint64_t>() : 0;
    const std::string name = bHasName ? call->params["name"].get<std::string>() : std::string{};
    if (!editorControl->selectEntity(uuid, name)) {
        completeCall(call, makeError(*call, "no entity matches that uuid or name in the authoring scene"));
        return;
    }

    completeCall(call, makeSuccess(*call, {{"uuid", editorControl->getSelectedEntityUuid()}}));
}

void AppAutomationControlService::handleCaptureScreenshot(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    if (_pendingScreenshot) {
        completeCall(call, makeError(*call, "a screenshot request is already in flight"));
        return;
    }

    const std::string outputPath = call->params.value("path", std::string{});
    if (outputPath.empty()) {
        completeCall(call, makeError(*call, "capture_screenshot requires params.path"));
        return;
    }

    const auto target = parseScreenshotTarget(call->params);
    if (!target) {
        completeCall(call, makeError(*call, "capture_screenshot params.target must be 'viewport' or 'presentation'"));
        return;
    }

    const uint64_t warmupTicks = call->params.value("warmup_frames", static_cast<uint64_t>(60));
    _pendingScreenshot          = ScreenshotRequest{
        .waiter             = call,
        .outputPath         = outputPath,
        .target             = *target,
        .earliestTick = App::currentHostTick() + warmupTicks,
    };
}

void AppAutomationControlService::handleQuit(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    app.requestQuit();
    completeCall(call, makeSuccess(*call));
}

void AppAutomationControlService::handleGetLogCensus(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    (void)app;
    const int      minLevel = call->params.value("min_level", 300);
    const uint64_t cursor   = call->params.value("cursor", static_cast<uint64_t>(0));
    const size_t   limit    = call->params.value("limit", static_cast<size_t>(40));

    auto&      census   = LogCensus::get();
    const auto snapshot = census.snapshot(minLevel, cursor, limit);

    nlohmann::json entries = nlohmann::json::array();
    for (const auto& entry : snapshot.entries) {
        entries.push_back({
            {"count", entry.count},
            {"level", entry.level},
            {"source", entry.source},
            {"sample", entry.sample},
            {"signature", entry.signature},
            {"first_frame", entry.firstFrame},
            {"last_frame", entry.lastFrame},
        });
    }

    // A line that repeats near every frame is a defect in the logging itself: it
    // costs a lock, a normalisation and an order-of-magnitude more log volume, and
    // it buries the warnings this call exists to surface.
    nlohmann::json spam = nlohmann::json::array();
    for (const auto& entry : census.tickSpam(120, 0.5, 10)) {
        spam.push_back({
            {"count", entry.count},
            {"source", entry.source},
            {"sample", entry.sample},
        });
    }

    completeCall(call, makeSuccess(*call, {
        {"frame", snapshot.currentFrame},
        {"total_lines", snapshot.totalLines},
        {"cursor", snapshot.cursor},
        {"entries", entries},
        {"tick_spam", spam},
    }));
}

void AppAutomationControlService::handleGetWorldViewState(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    auto* device = app.getRenderServices().getRenderRuntime();
    if (!device) {
        completeCall(call, makeError(*call, "render device is unavailable"));
        return;
    }

    const auto& renderServices = app.getRenderServices();
    const auto& displayedView  = renderServices.getDisplayedView();
    // Two different things, reported separately so neither has to stand in for
    // the other: the resolution the displayed View is asked to render at (a
    // setting), and the extent the renderer actually produced last tick (empty
    // when no View was displayed). A window resize changes neither.
    const Extent2D requestedResolution = renderServices.getRenderResolution();
    // What the renderer actually produced for the displayed View last frame: the
    // app knows which View that is, so it reads that View's output rather than
    // asking the renderer for "the current viewport".
    const RenderViewOutput* displayedViewOutput = renderServices.getDisplayedViewOutput();
    const Extent2D renderedExtent =
        displayedViewOutput ? displayedViewOutput->desc.extent : Extent2D{};

    nlohmann::json result = {
        {"is_stopped", app.isStopped()},
        {"is_runtime", app.isRuntimeMode()},
        {"is_simulation", app.isSimulationMode()},
        {"is_paused", app.isPaused()},
        {"camera_pos", {displayedView.cameraPos.x, displayedView.cameraPos.y, displayedView.cameraPos.z}},
        {"render_resolution", {
            {"width", requestedResolution.width},
            {"height", requestedResolution.height},
        }},
        {"rendered_viewport_extent", {
            {"width", renderedExtent.width},
            {"height", renderedExtent.height},
        }},
        {"frame_index", App::currentHostTick()},
        // How this frame maps view depth into the clip volume: 0..1 is the contract the
        // pipelines are built around, -1..1 is the OpenGL-era mapping and clips the near
        // half of an orthographic view. Reported as a value so an acceptance can assert
        // it instead of inferring it from pixels.
        // Where an orthographic authoring View starts drawing. Reported next to the
        // projection because the two together decide what a capture can contain.
        {"ortho_near_clip", [&]() -> nlohmann::json {
             IEditorAutomationControl* editorControl = getEditorAutomationControl(app);
             return editorControl ? nlohmann::json(editorControl->editorOrthoNearClip()) : nlohmann::json(nullptr);
         }()},
        {"camera_projection_z", [&]() -> nlohmann::json {
             IEditorAutomationControl* editorControl = getEditorAutomationControl(app);
             if (!editorControl) {
                 return nullptr;
             }
             const glm::mat4 projection = editorControl->getEditorCameraProjection();
             return nlohmann::json{
                 {"z_scale", projection[2][2]},
                 {"z_bias", projection[3][2]},
                 {"w_scale", projection[2][3]},
                 {"w_bias", projection[3][3]},
                 {"ndc_y_per_view_y", projection[1][1]},
             };
         }()},
    };

    completeCall(call, makeSuccess(*call, std::move(result)));
}

void AppAutomationControlService::handleCreateBillboardRegressionScene(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    Scene* scene = createBillboardRegressionScene(app);
    if (!scene) {
        completeCall(call, makeError(*call, "failed to create billboard regression scene"));
        return;
    }

    completeCall(call,
                 makeSuccess(*call,
                             {
                                 {"scene_name", scene->getName()},
                                 {"entity_count", scene->_entityMap.size()},
                             }));
}

void AppAutomationControlService::handleCreateDebugNormalsRegressionScene(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    const std::string geometryName   = call->params.value("geometry", std::string{"sphere"});

    EPrimitiveGeometry geometry = EPrimitiveGeometry::Sphere;
    if (geometryName == "cube") {
        geometry = EPrimitiveGeometry::Cube;
    } else if (geometryName == "cylinder") {
        geometry = EPrimitiveGeometry::Cylinder;
    } else if (geometryName == "cone") {
        geometry = EPrimitiveGeometry::Cone;
    } else if (geometryName == "plane") {
        geometry = EPrimitiveGeometry::Plane;
    }

    Scene* scene = createDebugNormalsRegressionScene(app, geometry);
    if (!scene) {
        completeCall(call, makeError(*call, "failed to create debug normals regression scene"));
        return;
    }

    uint32_t subjectEntityId = 0;
    if (Node* subject = scene->findNodeByPath("/RegressionSubject")) {
        if (Entity* entity = subject->getEntity()) {
            subjectEntityId = static_cast<uint32_t>(entity->getHandle());
        }
    }

    completeCall(call,
                 makeSuccess(*call,
                             {
                                 {"scene_name", scene->getName()},
                                 {"entity_count", scene->_entityMap.size()},
                                 {"subject_entity_id", subjectEntityId},
                                 {"geometry", geometryName},
                             }));
}

void AppAutomationControlService::handleCreateSprite2DRegressionScene(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    const float  cameraDistance   = call->params.value("camera_distance", 6.0f);
    const bool   bOccluderVisible = call->params.value("occluder_visible", true);
    const bool   bOrthographic    = call->params.value("projection", std::string{"perspective"}) == "orthographic";
    const float  orthoHalfHeight  = call->params.value("ortho_half_height", 2.0f);

    Scene* scene = createSprite2DRegressionScene(app, cameraDistance, bOccluderVisible, bOrthographic, orthoHalfHeight);
    if (!scene) {
        completeCall(call, makeError(*call, "failed to create sprite2d regression scene"));
        return;
    }

    // The smoke toggles the occluder to compare occluded and unoccluded frames,
    // so the id has to come back with the scene.
    uint32_t occluderEntityId = 0;
    if (Node* occluder = scene->findNodeByPath("/RegressionOccluder")) {
        if (Entity* entity = occluder->getEntity()) {
            occluderEntityId = static_cast<uint32_t>(entity->getHandle());
        }
    }

    completeCall(call,
                 makeSuccess(*call,
                             {
                                 {"scene_name", scene->getName()},
                                 {"entity_count", scene->_entityMap.size()},
                                 {"occluder_entity_id", occluderEntityId},
                             }));
}

void AppAutomationControlService::handleSetRenderSetting(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    const std::string key = call->params.value("key", std::string{});
    if (key.empty()) {
        completeCall(call, makeError(*call, "set_render_setting requires params.key"));
        return;
    }
    if (!call->params.contains("value")) {
        completeCall(call, makeError(*call, "set_render_setting requires params.value"));
        return;
    }

    // Render settings live in the "runtime" document, not "editor": the pipeline
    // reads them from there. A document write alone changes nothing on screen --
    // stages such as SSAO read their parameters once in init() -- so the pipeline
    // is reloaded, which re-runs that load path against the value just written.
    ConfigManager::get().set("runtime", key, call->params["value"]);
    app.getRenderServices().requestRenderPipelineReload();

    completeCall(call,
                 makeSuccess(*call,
                             {
                                 {"key", key},
                                 {"value", call->params["value"]},
                             }));
}

void AppAutomationControlService::handleSetEditorConfigValue(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    (void)app;

    const std::string key = call->params.value("key", std::string{});
    if (key.empty()) {
        completeCall(call, makeError(*call, "set_editor_config_value requires params.key"));
        return;
    }
    if (!call->params.contains("value")) {
        completeCall(call, makeError(*call, "set_editor_config_value requires params.value"));
        return;
    }

    auto editor = ConfigManager::Editor("editor");
    editor.setFlushOnDestroy(false);
    editor.set(key, call->params["value"]);
    const bool flushed = editor.flush();

    completeCall(call,
                 makeSuccess(*call,
                             {
                                 {"key", key},
                                 {"flushed", flushed},
                             }));
}

void AppAutomationControlService::handleSetDebugViewOption(App& app,
                                                           const AppAutomationControlServer::RequestPtr& call)
{
    const std::string key = call->params.value("key", std::string{});
    if (key.empty()) {
        completeCall(call, makeError(*call, "set_debug_view_option requires params.key"));
        return;
    }
    if (!call->params.contains("value")) {
        completeCall(call, makeError(*call, "set_debug_view_option requires params.value"));
        return;
    }

    auto& services = app.getRenderServices();
    if (!services.hasRenderRuntime()) {
        completeCall(call, makeError(*call, "set_debug_view_option requires a render runtime"));
        return;
    }

    // The value goes in force in this frame AND into the document the next start reads from.
    // A document write alone changes nothing on screen -- the editor loads the document once at
    // startup -- so calling it here and there would be two different meanings for one key.
    auto snapshot = services.getDebugRenderSettings();
    const bool   bStored =
        call->params["value"].is_boolean()
            ? debug_view_options::store(key.c_str(), call->params["value"].get<bool>())
            : debug_view_options::store(key.c_str(), call->params["value"].get<float>());
    if (!bStored) {
        completeCall(call, makeError(*call, "set_debug_view_option got an unknown key: " + key));
        return;
    }
    snapshot = debug_view_options::load(snapshot);
    services.requestDebugRenderSettings(snapshot);

    completeCall(call,
                 makeSuccess(*call,
                             {
                                 {"key", key},
                                 {"normals_enabled", snapshot.bDrawMeshNormals},
                                 {"length_scale", snapshot.normalLinesLengthScale},
                             }));
}

void AppAutomationControlService::handleSetDebugOverlay(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    // Names, not numbers: the enum is a forward-pipeline detail, and a smoke that
    // passes "2" is unreadable a month later. The mapping is asserted rather than
    // computed so a reordered enum fails loudly here instead of switching the wrong
    // overlay on screen.
    static const std::unordered_map<std::string, int> kModes = {
        {"none", 0}, {"normal_color", 1}, {"normal_dir", 2}, {"depth", 3}, {"uv", 4},
    };

    auto* runtime = app.getRenderServices().getRenderRuntime();
    if (!runtime) {
        completeCall(call, makeError(*call, "set_debug_overlay requires a render runtime"));
        return;
    }

    // A read with no "mode" answers what is drawn now, so a smoke can assert the
    // switch took effect instead of trusting the setter's reply.
    if (!call->params.contains("mode")) {
        completeCall(call, makeSuccess(*call, {{"mode", runtime->getDebugMode()}}));
        return;
    }

    const std::string name = call->params["mode"].is_number_integer()
                                 ? std::string{}
                                 : call->params["mode"].get<std::string>();
    int mode = call->params["mode"].is_number_integer() ? call->params["mode"].get<int>() : -1;
    if (mode < 0) {
        if (const auto it = kModes.find(name); it != kModes.end()) {
            mode = it->second;
        } else {
            completeCall(call, makeError(*call, "set_debug_overlay got an unknown mode: " + name));
            return;
        }
    }

    // The overlay lives on the active strategy, so it applies to the frame after
    // this call rather than to a frame already recorded.
    runtime->setDebugMode(mode);
    // Answer with what the strategy holds, not with what was asked: a pipeline
    // without this pass (deferred) keeps none, and a caller that reads only the
    // request would report an overlay it never got.
    completeCall(call, makeSuccess(*call, {{"mode", runtime->getDebugMode()}, {"name", name}}));
}

void AppAutomationControlService::handleSetEditorGizmosVisible(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    if (!call->params.contains("visible")) {
        completeCall(call, makeError(*call, "set_editor_gizmos_visible requires params.visible"));
        return;
    }

    const bool bVisible = call->params["visible"].get<bool>();

    // Show Editor Gizmos is an editor view option, so the call goes through the
    // editor that owns it instead of through app-wide render state.
    IEditorAutomationControl* editorControl = getEditorAutomationControl(app);
    if (!editorControl || !editorControl->setEditorGizmosVisible(bVisible)) {
        completeCall(call, makeError(*call, "set_editor_gizmos_visible requires a loaded editor"));
        return;
    }

    completeCall(call,
                 makeSuccess(*call,
                             {
                                 {"visible", bVisible},
                             }));
}

void AppAutomationControlService::handleSetEditorProjection(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    const std::string mode = call->params.value("mode", std::string{});
    if (mode != "orthographic" && mode != "perspective") {
        completeCall(call, makeError(*call, "set_editor_projection requires params.mode to be orthographic or perspective"));
        return;
    }

    // Ortho XY is an editor view option, so the call goes through the editor that
    // owns it instead of through app-wide render state.
    IEditorAutomationControl* editorControl = getEditorAutomationControl(app);
    if (!editorControl || !editorControl->setEditorOrthoXY(mode == "orthographic")) {
        completeCall(call, makeError(*call, "set_editor_projection requires a loaded editor"));
        return;
    }

    // An orthographic View keeps everything between the camera and the canvas in the
    // picture at full size, so a capture that wants the canvas alone has to say where
    // drawing starts.
    float nearClip = editorControl->editorOrthoNearClip();
    if (const auto requested = call->params.find("near_clip"); requested != call->params.end()) {
        if (!requested->is_number()) {
            completeCall(call, makeError(*call, "set_editor_projection expects params.near_clip to be a number of metres"));
            return;
        }
        editorControl->setEditorOrthoNearClip(requested->get<float>());
        nearClip = editorControl->editorOrthoNearClip();
    }

    completeCall(call, makeSuccess(*call, {{"mode", mode}, {"near_clip", nearClip}}));
}
void AppAutomationControlService::handleEntitySetMeshVisible(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    Scene* scene = nullptr;
    try {
        scene = &resolveCommandScene(call->params);
    }
    catch (const ScriptApiRegistry::Error& error) {
        completeCall(call, makeError(*call, error.what()));
        return;
    }

    const uint32_t entityId = call->params.value("id", 0u);
    if (entityId == 0) {
        completeCall(call, makeError(*call, "entity_set_mesh_visible requires params.id (uint)"));
        return;
    }

    entt::entity handle{entityId};
    if (!scene->_registry.valid(handle)) {
        completeCall(call, makeError(*call, "entity not valid"));
        return;
    }

    auto* renderer = scene->_registry.try_get<MeshRendererComponent>(handle);
    if (!renderer) {
        completeCall(call, makeError(*call, "entity does not have MeshRendererComponent"));
        return;
    }

    // Regression scenes toggle a debug cube. Hiding clears the mesh slot;
    // showing restores the same built-in geometry.
    const bool visible = call->params.value("visible", true);
    if (visible) {
        assignBuiltinCube(*renderer);
    }
    else {
        renderer->mesh.setAssetId(AssetId{}, {});
    }

    completeCall(call,
                 makeSuccess(*call,
                             {
                                 {"entity_id", entityId},
                                 {"visible", visible},
                                 {"primitive", visible ? "Cube" : "None"},
                             }));
}

void AppAutomationControlService::completeCall(const AppAutomationControlServer::RequestPtr& call, nlohmann::json response)
{
    _server.completeRequest(call, std::move(response));
}

nlohmann::json AppAutomationControlService::makeSuccess(const AppAutomationControlServer::Request& call,
                                                        nlohmann::json result) const
{
    return makeAutomationSuccess(call, std::move(result));
}

nlohmann::json AppAutomationControlService::makeError(const AppAutomationControlServer::Request& call,
                                                      std::string_view message) const
{
    return makeAutomationError(call, message);
}

} // namespace ya

#include "GameRuntime/Automation/AppAutomationControlService.h"

#include "GameRuntime/Automation/DebugTargetReadback.h"

#include <cctype>

#include "GameRuntime/App.h"
#include "ECS/Systems/JSScriptingSystem.h"
#include "GameRuntime/AppSceneServices.h"
#include "GameRuntime/Automation/EditorAutomationControl.h"
#include "GameRuntime/Lifecycle/AppAutomation.h"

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
#include "ECS/Systems/Components/SpotLightComponent.h"
#include "ECS/Component/RenderComponent.h"
#include "Scene3D/TransformComponent.h"
#include "ECS/Systems/Components/CameraComponent.h"
#include "Render/Adapters/Companion/CompanionManager.h"
#include "ECS/Systems/TransformSystem.h"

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
bool assignBuiltinCube(MeshRendererComponent& renderer)
{
    for (std::size_t i = 0; i < kBuiltinMeshAssets.size(); ++i) {
        if (kBuiltinMeshAssets[i].geometry != EPrimitiveGeometry::Cube) {
            continue;
        }
        renderer.mesh.setAssetId(builtinMeshIds()[i], builtinMeshHint(EPrimitiveGeometry::Cube));
        return true;
    }
    return false;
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

struct DirectionalLightInfo
{
    glm::vec3                direction = glm::vec3(0.0f, -1.0f, 0.0f);
    glm::vec3                color     = glm::vec3(1.0f);
    float                    intensity = 1.0f;
    std::optional<glm::vec3> position;
};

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

Scene* resolveControlScene(App& app)
{
    if (auto* editorControl = getEditorAutomationControl(app)) {
        if (Scene* authoringScene = editorControl->getAuthoringScene()) {
            return authoringScene;
        }
    }
    return app.getSceneServices().getActiveScene();
}

std::vector<std::string> enumerateComponentNames(const entt::registry& registry, entt::entity entity)
{
    std::vector<std::string> names;
    const auto& cache = ECSRegistry::get().getTypeIndexCache();
    for (const auto& [fname, typeIndex] : cache) {
        if (ECSRegistry::get().hasComponent(typeIndex, registry, entity)) {
            names.push_back(fname.c_str());
        }
    }
    return names;
}

nlohmann::json enumerateComponentDetails(const entt::registry& registry, entt::entity entity)
{
    nlohmann::json components = nlohmann::json::array();
    const auto& cache = ECSRegistry::get().getTypeIndexCache();
    for (const auto& [fname, typeIndex] : cache) {
        if (ECSRegistry::get().hasComponent(typeIndex, registry, entity)) {
            components.push_back(fname.c_str());
        }
    }
    return components;
}

std::optional<glm::vec3> findFirstPointLightPosition(Scene* scene)
{
    if (!scene) {
        return std::nullopt;
    }

    for (const auto& [entity, light, transform] :
         scene->getRegistry().view<PointLightComponent, TransformComponent>().each()) {
        (void)entity;
        if (light.intensity <= 0.0f) {
            continue;
        }
        return transform.getWorldPosition();
    }

    for (const auto& [entity, light, transform] :
         scene->getRegistry().view<SpotLightComponent, TransformComponent>().each()) {
        (void)entity;
        if (light.intensity <= 0.0f) {
            continue;
        }
        return transform.getWorldPosition();
    }

    return std::nullopt;
}

std::optional<DirectionalLightInfo> findFirstDirectionalLightInfo(Scene* scene)
{
    if (!scene) {
        return std::nullopt;
    }

    auto transformedView = scene->getRegistry().view<DirectionalLightComponent, TransformComponent>();
    for (const auto& [entity, light, transform] : transformedView.each()) {
        (void)entity;
        if (!light.bEnable || light.intensity <= 0.0f) {
            continue;
        }

        TransformSystem::computeWorldMatrix(&transform);
        glm::vec3 direction = transform.getForward();
        if (glm::length2(direction) <= std::numeric_limits<float>::epsilon()) {
            direction = light._direction;
        }

        return DirectionalLightInfo{
            .direction = glm::normalize(direction),
            .color     = light._color,
            .intensity = light.intensity,
            .position  = transform.getWorldPosition(),
        };
    }

    auto view = scene->getRegistry().view<DirectionalLightComponent>();
    for (const auto& [entity, light] : view.each()) {
        (void)entity;
        if (!light.bEnable || light.intensity <= 0.0f) {
            continue;
        }

        return DirectionalLightInfo{
            .direction = glm::normalize(light._direction),
            .color     = light._color,
            .intensity = light.intensity,
        };
    }

    return std::nullopt;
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
    _methods.add("get_point_light_pos", [this, &app](const RequestPtr& call) { handleGetPointLightPos(app, call); });
    _methods.add("get_directional_light_info", [this, &app](const RequestPtr& call) { handleGetDirectionalLightInfo(app, call); });
    _methods.add("set_render_pipeline", [this, &app](const RequestPtr& call) { handleSetRenderPipeline(app, call); });
    _methods.add("set_shadow_settings", [this, &app](const RequestPtr& call) { handleSetShadowSettings(app, call); });
    _methods.add("set_render_setting", [this, &app](const RequestPtr& call) { handleSetRenderSetting(app, call); });
    _methods.add("set_app_state", [this, &app](const RequestPtr& call) { handleSetAppState(app, call); });
    _methods.add("set_editor_camera", [this, &app](const RequestPtr& call) { handleSetEditorCamera(app, call); });
    _methods.add("select_entity", [this, &app](const RequestPtr& call) { handleSelectEntity(app, call); });
    _methods.add("capture_screenshot", [this, &app](const RequestPtr& call) { handleCaptureScreenshot(app, call); });
    _methods.add("capture_render_target", [this, &app](const RequestPtr& call) { handleCaptureRenderTarget(app, call); });
    _methods.add("quit", [this, &app](const RequestPtr& call) { handleQuit(app, call); });
    _methods.add("get_world_view_state", [this, &app](const RequestPtr& call) { handleGetWorldViewState(app, call); });
    _methods.add("list_overlay_sprites", [this, &app](const RequestPtr& call) { handleListOverlaySprites(app, call); });
    _methods.add("list_billboard_components", [this, &app](const RequestPtr& call) { handleListBillboardComponents(app, call); });
    _methods.add("list_scene_entities", [this, &app](const RequestPtr& call) { handleListSceneEntities(app, call); });
    _methods.add("get_entity_info", [this, &app](const RequestPtr& call) { handleGetEntityInfo(app, call); });
    _methods.add("find_entities_near", [this, &app](const RequestPtr& call) { handleFindEntitiesNear(app, call); });
    _methods.add("create_billboard_regression_scene", [this, &app](const RequestPtr& call) { handleCreateBillboardRegressionScene(app, call); });
    _methods.add("create_sprite2d_regression_scene", [this, &app](const RequestPtr& call) { handleCreateSprite2DRegressionScene(app, call); });
    _methods.add("set_editor_config_value", [this, &app](const RequestPtr& call) { handleSetEditorConfigValue(app, call); });
    _methods.add("set_editor_gizmos_visible", [this, &app](const RequestPtr& call) { handleSetEditorGizmosVisible(app, call); });
    _methods.add("entity_remove_component", [this, &app](const RequestPtr& call) { handleEntityRemoveComponent(app, call); });
    _methods.add("entity_set_mesh_visible", [this, &app](const RequestPtr& call) { handleEntitySetMeshVisible(app, call); });
    _methods.add("eval_js", [this, &app](const RequestPtr& call) { handleEvalJS(app, call); });
    _methods.add("invoke", [this, &app](const RequestPtr& call) { handleInvoke(app, call); });
    _methods.add("list_commands", [this, &app](const RequestPtr& call) { handleListCommands(app, call); });
}

void AppAutomationControlService::onTickCompleted(App&                         app,
                                                   IRender*                     render,
                                                   std::shared_ptr<RenderTexture> postprocessImage,
                                                   std::shared_ptr<RenderTexture> viewportImage,
                                                   std::shared_ptr<RenderTexture> presentationImage,
                                                   uint64_t                     hostTick)
{
    // A target capture owns its own waiter and does not touch the screenshot
    // state, so it runs before that early return rather than beside it.
    finishTargetCapture(app, render);

    if (!_pendingScreenshot) {
        return;
    }

    auto& screenshot = *_pendingScreenshot;
    AppScreenshotCapture::tryFinalize(hostTick, screenshot.state);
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

    if (!AppScreenshotCapture::request(render,
                                       AppAutomation::buildOffscreenJobQueueService(app),
                                       std::move(postprocessImage),
                                       std::move(viewportImage),
                                       std::move(presentationImage),
                                       screenshot.state,
                                       screenshot.outputPath,
                                       screenshot.target)) {
        completeCall(screenshot.waiter,
                     makeError(*screenshot.waiter, "failed to enqueue screenshot request"));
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
                                                            Extent2D        presentationExtent)
{
    if (!_pendingScreenshot) {
        return false;
    }

    return AppScreenshotCapture::appendPresentationCapture(
        hostTick,
        _pendingScreenshot->state,
        graph,
        presentationOutput,
        presentationExtent);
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

void AppAutomationControlService::handleGetPointLightPos(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    Scene* scene = resolveControlScene(app);
    if (!scene) {
        completeCall(call, makeError(*call, "no active scene available"));
        return;
    }

    const auto position = findFirstPointLightPosition(scene);
    if (!position) {
        completeCall(call, makeError(*call, "no point light found"));
        return;
    }

    completeCall(call,
                 makeSuccess(*call,
                             {
                                 {"position", {position->x, position->y, position->z}},
                             }));
}

void AppAutomationControlService::handleGetDirectionalLightInfo(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    Scene* scene = resolveControlScene(app);
    if (!scene) {
        completeCall(call, makeError(*call, "no active scene available"));
        return;
    }

    const auto info = findFirstDirectionalLightInfo(scene);
    if (!info) {
        completeCall(call, makeError(*call, "no directional light found"));
        return;
    }

    nlohmann::json result = {
        {"direction", {info->direction.x, info->direction.y, info->direction.z}},
        {"color", {info->color.x, info->color.y, info->color.z}},
        {"intensity", info->intensity},
    };
    if (info->position) {
        result["position"] = {info->position->x, info->position->y, info->position->z};
    }
    else {
        result["position"] = nullptr;
    }

    completeCall(call, makeSuccess(*call, std::move(result)));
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

void AppAutomationControlService::handleSetAppState(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    const std::string state = call->params.value("state", std::string{});
    if (state != "runtime" && state != "simulation" && state != "stopped") {
        completeCall(call, makeError(*call, "set_app_state requires state 'runtime', 'simulation' or 'stopped'"));
        return;
    }

    app.getTaskManager().registerTickTask([&app, state]() {
        if (state == "runtime" && app.isStopped()) {
            app.startRuntime();
        }
        else if (state == "simulation" && app.isStopped()) {
            app.startSimulation();
        }
        else if (state == "stopped") {
            if (app.isRuntimeMode()) {
                app.stopRuntime();
            }
            else if (app.isSimulationMode()) {
                app.stopSimulation();
            }
        }
    });

    completeCall(call, makeSuccess(*call, {{"state", state}}));
}

void AppAutomationControlService::handleSetEditorCamera(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    auto* editorControl = getEditorAutomationControl(app);
    if (!editorControl) {
        completeCall(call, makeError(*call, "editor automation control is unavailable"));
        return;
    }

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

        completeCall(call, makeSuccess(*call));
        return;
    }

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
    };

    completeCall(call, makeSuccess(*call, std::move(result)));
}

void AppAutomationControlService::handleListOverlaySprites(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    Scene* scene = resolveControlScene(app);
    if (!scene) {
        completeCall(call, makeError(*call, "no active scene available"));
        return;
    }

    nlohmann::json spritesArray = nlohmann::json::array();
    for (const auto& [entity, billboard, transform] : scene->getRegistry().view<BillboardComponent, TransformComponent>().each()) {
        // A light icon lives on its own generated companion entity, so the
        // sprite entity and the light it belongs to are two different ids.
        Entity* companion = scene->getEntityByEnttID(entity);
        Entity* host      = companion ? CompanionManager::hostOf(*companion) : nullptr;

        nlohmann::json entry = {
            {"world_center", {transform.getWorldPosition().x, transform.getWorldPosition().y, transform.getWorldPosition().z}},
            {"world_direction", {billboard.worldDirection.x, billboard.worldDirection.y, billboard.worldDirection.z}},
            {"screen_size_pixels", billboard.screenSizePixels},
            {"min_world_scale", billboard.minWorldScale},
            {"is_companion", CompanionManager::isGeneratedCompanion(*companion)},
            {"entity_id", static_cast<uint32_t>(entity)},
            {"host_entity_id", host ? static_cast<uint32_t>(host->getHandle()) : 0u},
        };
        spritesArray.push_back(std::move(entry));
    }

    completeCall(call,
                 makeSuccess(*call,
                             {
                                 {"count", spritesArray.size()},
                                 {"sprites", std::move(spritesArray)},
                             }));
}

void AppAutomationControlService::handleListBillboardComponents(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    Scene* scene = resolveControlScene(app);
    if (!scene) {
        completeCall(call, makeError(*call, "no active scene available"));
        return;
    }

    nlohmann::json billboards = nlohmann::json::array();
    for (const auto& [entity, billboard] : scene->getRegistry().view<BillboardComponent>().each()) {
        Entity* companion = scene->getEntityByEnttID(entity);
        Entity* host      = companion ? CompanionManager::hostOf(*companion) : nullptr;

        nlohmann::json entry = {
            {"entity_id", static_cast<uint32_t>(entity)},
            {"visible", billboard.bVisible},
            {"is_companion", CompanionManager::isGeneratedCompanion(*companion)},
            {"host_entity_id", host ? static_cast<uint32_t>(host->getHandle()) : 0u},
            {"screen_size_pixels", billboard.screenSizePixels},
            {"min_world_scale", billboard.minWorldScale},
            {"world_direction", {billboard.worldDirection.x, billboard.worldDirection.y, billboard.worldDirection.z}},
            {"texture_path", billboard.image.textureRef.getPath()},
        };
        billboards.push_back(std::move(entry));
    }

    completeCall(call,
                 makeSuccess(*call,
                             {
                                 {"count", billboards.size()},
                                 {"billboards", std::move(billboards)},
                             }));
}

void AppAutomationControlService::handleListSceneEntities(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    Scene* scene = resolveControlScene(app);
    if (!scene) {
        completeCall(call, makeError(*call, "no active scene available"));
        return;
    }

    nlohmann::json entities = nlohmann::json::array();
    for (const auto& [handle, entity] : scene->_entityMap) {
        entities.push_back({
            {"id", static_cast<uint32_t>(handle)},
            {"name", entity.name},
            {"components", enumerateComponentDetails(scene->_registry, handle)},
        });
    }

    completeCall(call,
                 makeSuccess(*call,
                             {
                                 {"count", entities.size()},
                                 {"entities", std::move(entities)},
                             }));
}

void AppAutomationControlService::handleGetEntityInfo(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    Scene* scene = resolveControlScene(app);
    if (!scene) {
        completeCall(call, makeError(*call, "no active scene available"));
        return;
    }

    const uint32_t entityId = call->params.value("id", 0u);
    if (entityId == 0 && !call->params.contains("name")) {
        completeCall(call, makeError(*call, "get_entity_info requires params.id (uint) or params.name (string)"));
        return;
    }

    // Find entity by id or name
    const Entity* target = nullptr;
    if (entityId != 0) {
        auto it = scene->_entityMap.find(entt::entity{entityId});
        if (it != scene->_entityMap.end()) {
            target = &it->second;
        }
    }
    else if (call->params.contains("name")) {
        const std::string name = call->params["name"].get<std::string>();
        for (const auto& [handle, entity] : scene->_entityMap) {
            if (entity.name == name) {
                target = &entity;
                break;
            }
        }
    }

    if (!target) {
        completeCall(call, makeError(*call, "entity not found"));
        return;
    }

    nlohmann::json result = {
        {"id", target->getId()},
        {"name", target->name},
        {"components", enumerateComponentDetails(scene->_registry, target->getHandle())},
    };

    // Detail fields for commonly-queried component types
    if (auto* transform = scene->_registry.try_get<TransformComponent>(target->getHandle())) {
        const glm::vec3 pos = transform->getWorldPosition();
        result["transform"] = {
            {"position", {pos.x, pos.y, pos.z}},
        };
    }

    // If has PointLightComponent, include light details
    if (auto* light = scene->_registry.try_get<PointLightComponent>(target->getHandle())) {
        result["point_light"] = {
            {"color", {light->color.x, light->color.y, light->color.z}},
            {"intensity", light->intensity},
        };
    }
    if (auto* spot = scene->_registry.try_get<SpotLightComponent>(target->getHandle())) {
        result["spot_light"] = {
            {"color", {spot->color.x, spot->color.y, spot->color.z}},
            {"intensity", spot->intensity},
            {"innerConeAngle", spot->_innerConeAngle},
            {"outerConeAngle", spot->_outerConeAngle},
        };
    }

    // If has DirectionalLightComponent, include light details
    if (auto* dlight = scene->_registry.try_get<DirectionalLightComponent>(target->getHandle())) {
        result["directional_light"] = {
            {"color", {dlight->_color.x, dlight->_color.y, dlight->_color.z}},
            {"intensity", dlight->intensity},
            {"enabled", dlight->bEnable},
        };
    }

    // If has RenderComponent, include layer info
    if (auto* renderComp = scene->_registry.try_get<RenderComponent>(target->getHandle())) {
        result["render"] = {
            {"layer", static_cast<int>(renderComp->RenderingLayer)},
        };
    }

    completeCall(call, makeSuccess(*call, std::move(result)));
}

void AppAutomationControlService::handleFindEntitiesNear(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    Scene* scene = resolveControlScene(app);
    if (!scene) {
        completeCall(call, makeError(*call, "no active scene available"));
        return;
    }

    const auto pos = parseVec3Param(call->params.value("position", nlohmann::json()));
    if (!pos) {
        completeCall(call, makeError(*call, "find_entities_near requires params.position as vec3"));
        return;
    }

    const float radius = call->params.value("radius", 5.0f);
    const float radiusSq = radius * radius;

    nlohmann::json entities = nlohmann::json::array();
    for (const auto& [handle, entity] : scene->_entityMap) {
        auto* transform = scene->_registry.try_get<TransformComponent>(handle);
        if (!transform) {
            continue;
        }

        const glm::vec3 entityPos = transform->getWorldPosition();
        const glm::vec3 delta = entityPos - *pos;
        const float distSq = glm::length2(delta);
        if (distSq > radiusSq) {
            continue;
        }

        entities.push_back({
            {"id", static_cast<uint32_t>(handle)},
            {"name", entity.name},
            {"position", {entityPos.x, entityPos.y, entityPos.z}},
            {"distance", std::sqrt(distSq)},
            {"components", enumerateComponentDetails(scene->_registry, handle)},
        });
    }

    completeCall(call,
                 makeSuccess(*call,
                             {
                                 {"center", {pos->x, pos->y, pos->z}},
                                 {"radius", radius},
                                 {"count", entities.size()},
                                 {"entities", std::move(entities)},
                             }));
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

void AppAutomationControlService::handleEntityRemoveComponent(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    Scene* scene = resolveControlScene(app);
    if (!scene) {
        completeCall(call, makeError(*call, "no active scene available"));
        return;
    }

    const uint32_t entityId = call->params.value("id", 0u);
    if (entityId == 0) {
        completeCall(call, makeError(*call, "entity_remove_component requires params.id (uint)"));
        return;
    }

    if (!call->params.contains("component") || !call->params["component"].is_string()) {
        completeCall(call, makeError(*call, "entity_remove_component requires params.component (string)"));
        return;
    }

    entt::entity handle{entityId};
    if (!scene->_registry.valid(handle)) {
        completeCall(call, makeError(*call, "entity not valid"));
        return;
    }

    const FName componentName(call->params["component"].get<std::string>());
    const bool ok = ECSRegistry::get().removeComponent(componentName, scene->getRegistry(), handle);

    completeCall(call,
                 makeSuccess(*call,
                             {
                                 {"removed", ok},
                                 {"component", componentName.c_str()},
                                 {"entity_id", entityId},
                             }));
}

void AppAutomationControlService::handleEntitySetMeshVisible(App& app, const AppAutomationControlServer::RequestPtr& call)
{
    Scene* scene = resolveControlScene(app);
    if (!scene) {
        completeCall(call, makeError(*call, "no active scene available"));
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

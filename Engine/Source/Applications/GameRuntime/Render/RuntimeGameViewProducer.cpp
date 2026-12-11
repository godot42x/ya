#include "GameRuntime/Render/RuntimeGameViewProducer.h"

#include "GameRuntime/App.h"
#include "GameRuntime/Render/SceneCameraQuery.h"

#include "Core/Reflection/Reflection.h"
#include "Core/Scripting/ScriptBindings.h"
#include "Core/TypeIndex.h"
#include "ECS/Entity.h"
#include "ECS/Systems/Components/CameraComponent.h"
#include "Render3D/Common/RenderFeatures.h"
#include "Scene/Core/Scene.h"

namespace ya
{

RuntimeGameViewProducer::FPresentedCamera RuntimeGameViewProducer::presentedCamera() const
{
    FPresentedCamera presented;
    if (_app == nullptr) {
        return presented;
    }
    presented.extentPx = _app->getRenderServices().getRenderResolution().toVec2();
    Scene* scene = _app->getSceneServices().getActiveScene();
    Entity* cameraEntity = scene != nullptr ? findPrimaryCamera(*scene) : nullptr;
    if (cameraEntity != nullptr && cameraEntity->hasComponent<CameraComponent>()) {
        presented.entity = cameraEntity;
        presented.camera = cameraEntity->getComponent<CameraComponent>();
    }
    return presented;
}

glm::vec2 RuntimeGameViewProducer::viewSize() const
{
    const FPresentedCamera view = presentedCamera();
    return view.camera != nullptr ? view.camera->viewSize(view.extentPx) : view.extentPx;
}

float RuntimeGameViewProducer::viewAspect() const
{
    const FPresentedCamera view = presentedCamera();
    if (view.camera != nullptr) {
        return view.camera->viewAspect(view.extentPx);
    }
    return view.extentPx.x > 0.0f && view.extentPx.y > 0.0f ? view.extentPx.x / view.extentPx.y : 1.0f;
}

glm::vec2 RuntimeGameViewProducer::screenToWorld(float windowX, float windowY) const
{
    const FPresentedCamera view = presentedCamera();
    if (view.camera == nullptr || view.entity == nullptr) {
        throw script::ScriptError("screenToWorld: no primary camera");
    }
    if (view.extentPx.x <= 0.0f || view.extentPx.y <= 0.0f) {
        throw script::ScriptError("screenToWorld: view has no pixel size");
    }
    // The script hands over a window point (input:getMousePosition()); the map
    // that turns it into the View's device pixels is the app's pointer map.
    const glm::vec2 windowPoint{windowX, windowY};
    const glm::vec2 pixel = _app->windowPointToViewPixels(windowPoint).value_or(windowPoint);
    if (const std::optional<glm::vec2> world = view.camera->screenToWorld(pixel, view.extentPx)) {
        return *world;
    }
    throw script::ScriptError("screenToWorld: camera does not cross the z=0 plane");
}

glm::vec2 RuntimeGameViewProducer::worldToScreen(float worldX, float worldY) const
{
    const FPresentedCamera view = presentedCamera();
    if (view.camera == nullptr || view.entity == nullptr) {
        throw script::ScriptError("worldToScreen: no primary camera");
    }
    if (view.extentPx.x <= 0.0f || view.extentPx.y <= 0.0f) {
        throw script::ScriptError("worldToScreen: view has no pixel size");
    }
    if (const std::optional<glm::vec2> pixel = view.camera->worldToScreen(glm::vec2(worldX, worldY), view.extentPx)) {
        return *pixel;
    }
    throw script::ScriptError("worldToScreen: point behind the camera");
}

void RuntimeGameViewProducer::collectSceneViews(const SceneViewCollectContext& context,
                                               SceneViewCollector&            collector)
{
    // Detach yields the panel back to the editor camera. Declaring nothing
    // here is what makes that camera the display; the scene keeps simulating.
    if (!_app || !context.activeScene || !_app->isRuntimeMode() || _app->isGameplayViewportYielded()) {
        return;
    }

    SceneViewDesc primary{
        .scene        = context.activeScene,
        .viewId       = displayRootKey().viewId(),
        // Fills the host viewport, so its offscreen rect is the host's render
        // resolution. The window is not consulted: how this image is presented is
        // the presentation pass's business.
        .outputRect = Rect2D{.pos = {0.0f, 0.0f}, .extent = context.renderResolution.toVec2()},
        .pixelDensity = context.pixelDensity > 0.0f ? context.pixelDensity : 1.0f,
        // Generated editor companions are editor furniture and this is the game
        // view, so it draws authored content, always. "Show Editor Gizmos" is
        // the editor's view option; it never reaches a view the editor does not
        // declare.
        .features = toMask(ERenderFeature::Game),
    };

    Entity* camera = findPrimaryCamera(*context.activeScene);
    if (camera && camera->isValid() && camera->hasComponent<CameraComponent>()) {
        auto* cameraComponent = camera->getComponent<CameraComponent>();
        const glm::vec2 outputExtent = context.renderResolution.toVec2();
        const CameraRenderMatrices frame = buildCameraRenderMatrices(*cameraComponent, camera, outputExtent);
        primary.view       = frame.view;
        primary.projection = frame.projection;
        primary.cameraPos  = frame.cameraPos;
        primary.fovYRadians = glm::radians(cameraComponent->_fov);
        primary.bOrthographic = frame.projectionKind == ECameraProjection::Orthographic;
        // The view is rendered from that camera, so that camera's own generated
        // body is not part of what it sees.
        primary.viewOwner = camera->getHandle();
    }

    collector.declare(primary);
}

} // namespace ya

// The game's view is the script `world` module's view surface: a script asks
// where the view is and where a point lands on the game plane. The module
// receiver is the running App's own game viewport, so nothing here goes through
// the host's script context.
YA_REFLECT_BEGIN_EXTERNAL(ya::RuntimeGameViewProducer)
YA_REFLECT_METHOD(viewSize, .tooltip("Size of the presentation view in pixels."))
YA_REFLECT_METHOD(screenToWorld, .tooltip("Presentation pixel to world position."))
YA_REFLECT_METHOD(worldToScreen, .tooltip("World position to presentation pixel."))
YA_REFLECT_METHOD(viewAspect, .tooltip("Presentation view aspect ratio."))
YA_REFLECT_END_EXTERNAL()

YA_SCRIPT_MODULE_INSTANCE(ya::RuntimeGameViewProducer, "world", []() -> void* {
    if (ya::App* app = ya::App::get(); app != nullptr) {
        return static_cast<void*>(&app->getGameViewProducer());
    }
    // No App (a bare script state): the empty view answers like an empty host --
    // zero size, no camera -- so the module's other functions still load.
    static ya::RuntimeGameViewProducer sNoApp;
    return static_cast<void*>(&sNoApp);
});

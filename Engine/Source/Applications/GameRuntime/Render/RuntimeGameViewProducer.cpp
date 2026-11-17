#include "GameRuntime/Render/RuntimeGameViewProducer.h"

#include "GameRuntime/App.h"
#include "GameRuntime/Render/SceneCameraQuery.h"

#include "ECS/Systems/Components/CameraComponent.h"
#include "Render3D/Common/RenderFeatures.h"

namespace ya
{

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
        // The runtime Scene is live: animation, script transforms and physics
        // change every tick without touching the deck's authored revision. The
        // game view therefore declares its own revision so snapshots are not
        // reused with a stale skinning pose.
        .sceneRevision = context.hostTick,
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
        // The view is rendered from that camera, so that camera's own generated
        // body is not part of what it sees.
        primary.viewOwner = camera->getHandle();
    }

    collector.declare(primary);
}

} // namespace ya

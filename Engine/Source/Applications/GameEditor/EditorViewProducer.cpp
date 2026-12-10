#include "GameEditor/EditorViewProducer.h"

#include "GameEditor/EditorLayer.h"
#include "GameRuntime/App.h"
#include "GameRuntime/AppRenderServices.h"

#include "Core/Camera/Camera.h"
#include "ECS/Systems/Components/CameraComponent.h"
#include "Render3D/Common/SceneViewDesc.h"
#include "Scene3D/TransformComponent.h"

namespace
{

} // namespace

namespace ya
{

namespace
{
/// Place a dest rect in the host display RT (origin at the RT top-left).
/// Editor layout policy for the camera preview inside the authoring panel;
/// moved out of Render3D, which never knew what a preview was.
[[nodiscard]] Rect2D makeViewDisplayInsetRect(const glm::vec2& hostExtent,
                                              float            widthFraction  = 0.22f,
                                              float            marginFraction = 0.02f)
{
    if (hostExtent.x <= 1.0f || hostExtent.y <= 1.0f) {
        return {};
    }

    const float safeWidthFraction  = std::clamp(widthFraction, 0.05f, 0.5f);
    const float safeMarginFraction = std::clamp(marginFraction, 0.2f, 0.2f);
    const float margin             = std::max(hostExtent.x, hostExtent.y) * safeMarginFraction;
    float       width              = hostExtent.x * safeWidthFraction;
    float       height             = width * (hostExtent.y / hostExtent.x);
    if (height + margin * 2.0f > hostExtent.y) {
        height = std::max(1.0f, hostExtent.y - margin * 2.0f);
        width  = height * (hostExtent.x / hostExtent.y);
    }
    width  = std::max(1.0f, std::min(width, hostExtent.x - margin));
    height = std::max(1.0f, std::min(height, hostExtent.y - margin));

    return Rect2D{
        .pos    = {hostExtent.x - margin - width, hostExtent.y - margin - height},
        .extent = {width, height},
    };
}

} // namespace

Rect2D EditorViewProducer::previewRect(const Rect2D& authoringRect)
{
    return makeViewDisplayInsetRect(authoringRect.extent);
}

void EditorViewProducer::collectSceneViews(const SceneViewCollectContext& context,
                                          SceneViewCollector&            collector)
{
    if (!_app || !_layer || !context.activeScene) {
        return;
    }

    // No viewport on screen means declaring nothing at all. The viewport is a
    // docked tab and the dock detaches its widget when another tab in the stack
    // is selected, so this is the ordinary "the user is looking at the Inspector"
    // case, not an error state. Gating here rather than making the passes skip
    // their work keeps the decision with the View's owner: no View means no
    // family, no targets, no graph.
    if (!_layer->isViewportShown()) {
        return;
    }

    // Generated editor companions are editor furniture: the authoring view draws
    // them while the app is stopped and on request afterwards, a camera preview
    // shows what that camera sees, and the game view never draws them. The
    // request itself is the editor's own view option, so it is read from the
    // editor rather than from app-wide render state.
    const FRenderFeatureMask gizmoFeature = toMask(ERenderFeature::Gizmo);
    const FRenderFeatureMask baseFeatures = toMask(ERenderFeature::Game);
    // Play owns the panel until Detach. Detach keeps the session running and
    // shows this camera again; the game producer declares nothing that frame.
    const bool bEditorOwnsViewport = !_app->isRuntimeMode() || _layer->isRuntimeInputDetached();

    // Runtime-with-control is the game's frame: the editor's companion
    // furniture follows whoever owns the viewport, so Detach brings it back
    // (Simulation and stopped sessions keep the authoring behaviour).
    const bool               bEditorGizmos =
        _app->isStopped() || (_layer->isEditorGizmoShown() && bEditorOwnsViewport);

    // The authoring panel's geometry is the editor's own fact: the editor
    // declares it rather than pushing it into host state and reading it back.
    const Rect2D authoringRect = _layer->getViewportRect();
    const float  density       = _layer->viewportPixelDensity();
    const glm::vec2 deviceExtent = devicePixelExtent(authoringRect.extent, density);

    if (bEditorOwnsViewport) {
        const FreeCamera& editorCamera = _layer->getCamera();
        // Game UI is placed at outputRect.pos inside the view image. The game
        // view uses the origin, so a detached Play panel does too; otherwise
        // the dialogue card lands at the chrome offset and leaves the image.
        const glm::vec2 outputPos = _app->isRuntimeMode() ? glm::vec2(0.0f, 0.0f) : authoringRect.pos;

        // A sequence that is playing and bound to a camera entity owns the
        // authoring view while it runs. The matrices come from the same builder
        // the camera-preview inset uses, so the two views agree about framing.
        // Only the values handed to the collector change: the editor's
        // FreeCamera is not touched, so "stop" restores it by construction.
        glm::mat4   view       = editorCamera.getViewMatrix();
        glm::mat4   projection = editorCamera.getProjectionMatrix();
        glm::vec3   cameraPos  = editorCamera.getPosition();
        float       fovYRadians = glm::radians(editorCamera.getFov());
        bool        bOrthographic = editorCamera.projectionType == FreeCamera::EProjectionType::Orthographic;
        entt::entity viewOwner = entt::null;
        if (Entity* sequenceCamera = _layer->sequenceCameraEntity(*context.activeScene)) {
            auto* sequenceCameraComponent = sequenceCamera->tryGetComponent<CameraComponent>();
            if (sequenceCameraComponent != nullptr &&
                sequenceCamera->tryGetComponent<TransformComponent>() != nullptr) {
                const CameraRenderMatrices frame =
                    buildCameraRenderMatrices(*sequenceCameraComponent, sequenceCamera, deviceExtent);
                view      = frame.view;
                projection = frame.projection;
                cameraPos = frame.cameraPos;
                fovYRadians = glm::radians(sequenceCameraComponent->_fov);
                bOrthographic = frame.projectionKind == ECameraProjection::Orthographic;
                // The view is rendered from this entity: its own companion
                // geometry stays out, exactly like the camera preview.
                viewOwner = sequenceCamera->getHandle();
            }
        }

        collector.declare(SceneViewDesc{
            .scene        = context.activeScene,
            .viewId       = authoringKey().viewId(),
            .view         = view,
            .projection   = projection,
            .cameraPos    = cameraPos,
            .fovYRadians  = fovYRadians,
            .bOrthographic = bOrthographic,
            .outputRect   = Rect2D{.pos = outputPos, .extent = deviceExtent},
            .pixelDensity = density > 0.0f ? density : 1.0f,
            .features     = baseFeatures | (bEditorGizmos ? gizmoFeature : 0u),
            .viewOwner    = viewOwner,
        });
    }

    // The preview shows the camera the user selected. Which camera that is stays
    // the editor's choice.
    Entity* previewCamera = _layer->getCameraPreviewEntity();
    if (!previewCamera) {
        return;
    }
    auto* cameraComponent    = previewCamera->tryGetComponent<CameraComponent>();
    auto* transformComponent = previewCamera->tryGetComponent<TransformComponent>();
    if (!cameraComponent || !transformComponent) {
        return;
    }

    const Rect2D previewRect = EditorViewProducer::previewRect(authoringRect);
    if (previewRect.extent.x <= 0.0f || previewRect.extent.y <= 0.0f) {
        return;
    }
    const Rect2D previewOutput{
        .pos    = {0.0f, 0.0f},
        .extent = devicePixelExtent(previewRect.extent, density),
    };
    const CameraRenderMatrices frame =
        buildCameraRenderMatrices(*cameraComponent, previewCamera, previewOutput.extent);
    collector.declare(SceneViewDesc{
        .scene             = context.activeScene,
        .viewId            = previewKey().viewId(),
        .view              = frame.view,
        .projection        = frame.projection,
        .cameraPos         = frame.cameraPos,
        .fovYRadians       = glm::radians(cameraComponent->_fov),
        .outputRect      = previewOutput,
        .pixelDensity    = density > 0.0f ? density : 1.0f,
        // The preview is material, not the display: it renders into its own
        // image, and the viewport chrome samples it. Declaring it
        // non-display-root is what keeps the authoring viewport (declared by
        // the same producer) as the display root.
        .bDisplayRoot    = false,
        // What that camera sees, and only that: a preview is not an authoring
        // view, so it draws no generated editor companions.
        .features          = baseFeatures,
        .viewOwner         = previewCamera->getHandle(),
    });
}

} // namespace ya

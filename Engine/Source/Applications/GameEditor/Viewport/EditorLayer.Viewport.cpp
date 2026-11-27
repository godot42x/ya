#include "GameEditor/EditorLayerInternal.h"

namespace ya
{
std::vector<RenderOverlayText2D> EditorLayer::buildViewportCameraOverlayTexts() const
{
    if (!_bShowViewportCameraOverlay) {
        return {};
    }

    const glm::vec3 position = _camera.getPosition();
    // Angles rather than a direction vector: the overlay exists to answer "which
    // way is the camera facing", and a unit vector makes the reader do the
    // trigonometry. The camera stores Euler degrees already. ASCII only: the
    // overlay font is a subset without a degree glyph.
    const float yaw   = _camera._rotation.y;
    const float pitch = _camera._rotation.x;

    std::vector<RenderOverlayText2D> texts;
    texts.reserve(2);
    texts.push_back(RenderOverlayText2D{
        .text        = std::format("Pos {:+.2f} {:+.2f} {:+.2f}", position.x, position.y, position.z),
        .viewPos = {kViewportCameraOverlayMarginX, kViewportCameraOverlayMarginY},
        .color       = {0.92f, 0.92f, 0.92f, 0.92f},
        .fontSize    = 16,
        .depth       = 0.0f,
    });
    texts.push_back(RenderOverlayText2D{
        .text        = std::format("Yaw {:+.1f}  Pitch {:+.1f}", yaw, pitch),
        .viewPos = {kViewportCameraOverlayMarginX, kViewportCameraOverlayMarginY + 18.0f + kViewportCameraOverlayLineSpacing},
        .color       = {0.75f, 0.86f, 1.0f, 0.92f},
        .fontSize    = 16,
        .depth       = 0.0f,
    });
    return texts;
}



bool EditorLayer::screenToViewport(float screenX, float screenY, float& outX, float& outY) const
{
    // Check if point is within viewport bounds
    if (screenX < _viewportBounds[0].x || screenX > _viewportBounds[1].x ||
        screenY < _viewportBounds[0].y || screenY > _viewportBounds[1].y)
    {
        return false;
    }

    // The camera preview panel is chrome stacked on the world image, so a point
    // on it is not a point on the world: mapping it would pick whatever the
    // world shows underneath the panel. The GUI router already gives such a
    // point to the panel; this is the world side of the same rule.
    if (_viewportPreviewPanelRect.extent.x > 0.0f && _viewportPreviewPanelRect.extent.y > 0.0f &&
        screenX >= _viewportPreviewPanelRect.pos.x &&
        screenX <= _viewportPreviewPanelRect.pos.x + _viewportPreviewPanelRect.extent.x &&
        screenY >= _viewportPreviewPanelRect.pos.y &&
        screenY <= _viewportPreviewPanelRect.pos.y + _viewportPreviewPanelRect.extent.y)
    {
        return false;
    }

    // Transform to viewport-local coordinates (0,0 at top-left of viewport)
    outX = screenX - _viewportBounds[0].x;
    outY = screenY - _viewportBounds[0].y;

    return true;
}

bool EditorLayer::screenToViewport(const glm::vec2 in, glm::vec2& out) const
{
    return screenToViewport(in.x, in.y, out.x, out.y);
}

} // namespace ya

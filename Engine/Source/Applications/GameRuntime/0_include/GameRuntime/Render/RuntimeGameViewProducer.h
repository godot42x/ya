#pragma once

#include "Core/Base.h"
#include "Render3D/Common/SceneViewProducer.h"

#include <glm/glm.hpp>

namespace ya
{

struct App;
struct CameraComponent;
struct Entity;
struct Scene;

/// The game's world viewport. While the App is running a Scene it declares the
/// primary view from the game camera; in authoring states it declares nothing,
/// because the editor owns that viewport and declares it from the editor
/// camera. Detach is the same hand-off during Play: the editor is showing the
/// panel again, so this producer declares nothing and the game keeps ticking.
class YA_GAME_RUNTIME_API RuntimeGameViewProducer final : public ISceneViewProducer
{
  public:
    /// The game's owner id. Values name a product, not a registration slot: a
    /// key that shifted because somebody registered a producer earlier would not
    /// be a stable key. `App::addSceneViewProducer` asserts registered owners
    /// stay distinct.
    static constexpr SceneViewOwnerId kViewOwner = 1;
    /// The game's world viewport inside that owner. The editor's authoring
    /// viewport is a different owner declaring its own primary View, so neither
    /// has to know the other exists.
    static constexpr uint32_t         kDisplayRootLocalId = 1;
    /// The Views this producer owns while it is registered.
    static constexpr uint32_t         kOwnedLocalIds[]    = {kDisplayRootLocalId};

    void bind(App& app) { _app = &app; }

    [[nodiscard]] SceneViewOwnerId viewOwner() const override { return kViewOwner; }
    [[nodiscard]] SceneViewKey     displayRootKey() const { return viewKey(kDisplayRootLocalId); }
    [[nodiscard]] std::span<const uint32_t> ownedViewLocalIds() const override
    {
        return kOwnedLocalIds;
    }

    void collectSceneViews(const SceneViewCollectContext& context,
                           SceneViewCollector&            collector) override;

    // === The view's own queries (the script `world` module's view surface) ===
    //
    // These read the App's live view: the Scene's primary camera and the
    // presented resolution. They do not depend on whether this producer declared
    // a View this frame -- a yielded viewport keeps the game ticking, so the
    // answers stay the ones the game was written against.

    /// `world.viewSize()`: pixel-perfect orthographic framing in world units,
    /// otherwise the presented view's pixel size.
    [[nodiscard]] glm::vec2 viewSize() const;

    /// `world.viewAspect()`: the same presented view as a width/height ratio.
    [[nodiscard]] float viewAspect() const;

    /// `world.screenToWorld(x, y)`: a window point to a world point on the z=0
    /// plane, through the same pointer map the game's UI uses, then the camera's
    /// own view/projection inverted. Throws when there is nothing to invert.
    [[nodiscard]] glm::vec2 screenToWorld(float windowX, float windowY) const;

    /// `world.worldToScreen(x, y)`: the twin -- a world point on that plane to
    /// a presented View pixel.
    [[nodiscard]] glm::vec2 worldToScreen(float worldX, float worldY) const;

  private:
    /// The camera the presented view renders from, with that view's output in
    /// device pixels. A null camera is "the Scene has no camera" -- the extent
    /// is still a real answer.
    struct FPresentedCamera
    {
        const CameraComponent* camera   = nullptr;
        Entity*                entity   = nullptr;
        glm::vec2              extentPx = glm::vec2(0.0f);
    };

    [[nodiscard]] FPresentedCamera presentedCamera() const;

    App* _app = nullptr;
};

} // namespace ya

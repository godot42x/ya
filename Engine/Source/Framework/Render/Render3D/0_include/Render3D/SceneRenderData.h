#pragma once

#include "Render3D/Material/Material.h"
#include "Scene2D/SpriteDrawOrder.h"
#include "Render3D/Common/RenderFeatures.h"
#include "Render3D/Common/RenderViewSceneResources.h"
#include "Resource/Mesh.h"
#include "RHI/Core/Texture.h"
#include "RHI/RenderDefines.h"
#include "Common.Limits.slang.h"

#include <glm/glm.hpp>
#include <array>
#include <memory>
#include <iterator>
#include <numeric>
#include <span>
#include <vector>

namespace ya
{

using slang_types::Common::Limits::MAX_BONE_COUNT;

struct RenderSkinningPalette
{
    std::array<glm::mat4, MAX_BONE_COUNT> boneMatrices{};

    RenderSkinningPalette()
    {
        boneMatrices.fill(glm::mat4(1.0f));
    }
};

/// A single renderable instance snapshot — everything the draw call needs.
struct RenderDrawItem
{
    glm::mat4 worldMatrix;     // from TransformComponent::getTransform()
    Mesh*     mesh;            // raw pointer: Mesh lifetime is managed by AssetManager
    Material* material;        // raw pointer: Material lifetime is managed by MaterialFactory
    uint32_t  materialIndex;   // material->getIndex(), used for descriptor set lookup
    uint32_t  entityId  = 0;   // raw entt entity handle, written by the entity-id pick pass
    float     sortKey;         // distance to camera (or other sort criterion)
    int32_t   skinningPaletteIndex = -1; // -1 means static draw, otherwise index into ViewRenderData::skinningPalettes
    /// Which views may draw this item. Authored content is `Game`; a generated
    /// editor companion is `Gizmo`, so a game view drops it without the owning
    /// component having to know about views at all.
    FRenderFeatureMask features = toMask(ERenderFeature::Game);
    /// Host entity when this item belongs to a generated companion; 0 for
    /// authored entities. A camera's own preview view drops its own body.
    uint32_t  hostEntityId = 0;
};

/// One authored scene sprite, ready for the scene's sprite pass.
///
/// Extracted once per (Scene, sceneRevision) and shared by every View, so it
/// holds no camera state: which sprites a View sees and in which order is the
/// View's own bucket (ViewSpriteBucket). The component's transform is already
/// folded into the world axes, so expanding the quad needs no view matrix, and
/// the resolved texture binding keeps the GPU texture alive for as long as the
/// candidate exists -- a recording may not reference a texture that dies before
/// its submission completed.
struct WorldSpriteCandidate
{
    /// Quad centre in world space. With the default pivot this is the entity
    /// position; any other pivot shifts it so that point stays on the entity.
    glm::vec3 worldCenter = glm::vec3(0.0f);
    /// World axes scaled by the authored size: the quad corner at quad-space
    /// (cx, cy) sits at `worldCenter + axisX * cx + axisY * cy`, with cx and cy
    /// in [-0.5, 0.5]. Projection is what makes a far sprite look smaller; the
    /// quad itself is never resized from camera distance or FOV.
    glm::vec3 axisX = glm::vec3(0.5f, 0.0f, 0.0f);
    glm::vec3 axisY = glm::vec3(0.0f, 0.5f, 0.0f);
    /// Atlas window (u0, v0, u1, v1) with the component's flip flags applied.
    glm::vec4 uvRect = glm::vec4(0.0f, 0.0f, 1.0f, 1.0f);
    glm::vec4 tint   = glm::vec4(1.0f);
    /// Resolved texture + sampler. Only drawable sprites are extracted, so this
    /// is never the "still loading" empty binding.
    TextureBinding texture{};
    /// Painter key. Filled at extraction; texel snap rewrites `yKey` from
    /// `sortPointY` before the view sorts.
    SpriteDrawKey  drawKey{};
    /// World y of the sort point (sprite pivot, or the tile's cell centre)
    /// after texel snap. Y-sort off still stores it, and `drawKey.yKey` stays 0.
    float          sortPointY = 0.0f;
    /// Which views may draw this sprite; a generated companion would take its
    /// host's set, exactly like RenderDrawItem::features.
    FRenderFeatureMask features = toMask(ERenderFeature::Game);
    /// Host entity when this candidate is a generated companion; 0 for authored
    /// sprites.
    uint32_t hostEntityId = 0;
    /// Whether the sprite texel snap may move this candidate. Sprites and tiles
    /// are authored on the tilemap's texel grid, so snapping their quads keeps
    /// the pixel art aligned. Text is not: its glyph positions come from a
    /// layout engine (advances, bearings, baselines) measured in font-raster
    /// pixels, and snapping them to a different grid quantizes the spacing and
    /// the outline into visible jitter. Text opts out and lays out as measured.
    bool bSnapToTexelGrid = true;
};
struct RenderShadingDrawBuckets
{
    std::vector<RenderDrawItem> pbrDrawItems;
    std::vector<RenderDrawItem> phongDrawItems;
    std::vector<RenderDrawItem> unlitDrawItems;
    std::vector<RenderDrawItem> simpleDrawItems;
    std::vector<RenderDrawItem> fallbackDrawItems;

    void clear()
    {
        pbrDrawItems.clear();
        phongDrawItems.clear();
        unlitDrawItems.clear();
        simpleDrawItems.clear();
        fallbackDrawItems.clear();
    }

    [[nodiscard]] size_t totalDrawCount() const
    {
        return pbrDrawItems.size() + phongDrawItems.size() +
               unlitDrawItems.size() + simpleDrawItems.size() +
               fallbackDrawItems.size();
    }
};

struct RenderMeshClassDrawBuckets
{
    RenderShadingDrawBuckets staticMeshes;
    RenderShadingDrawBuckets skinnedMeshes;

    void clear()
    {
        staticMeshes.clear();
        skinnedMeshes.clear();
    }

    [[nodiscard]] size_t totalDrawCount() const
    {
        return staticMeshes.totalDrawCount() + skinnedMeshes.totalDrawCount();
    }
};

/// Scene-owned directional light data. It deliberately contains no camera or
/// shadow projection state so the snapshot can be shared by multiple views.
struct SceneDirectionalLightData
{
    glm::vec3 direction = glm::vec3(0.0f, 0.0f, -1.0f);
    glm::vec3 color     = glm::vec3(1.0f);
    float     intensity = 1.0f;
};

/// Scene-owned point light data. Shadow matrices are generated for each view
/// when the pipeline-facing ViewRenderData is prepared.
/// LightInstanceKind::Spot from Common/LightInstance.slang. The shader enum is
/// the definition; this is the one C++ spelling of the same value.
constexpr uint32_t kSpotLightKind = 1u;

/// The shadow map a light reads, written by the View's selection: the slice it
/// owns and the view-projection that renders it. mapIndex == -1 means the View
/// gave this light no map, and the shading term never samples.
struct SceneLightShadow
{
    glm::mat4 viewProjection{1.0f};
    int32_t   mapIndex = -1;
};

struct SceneLightInstanceData
{
    glm::vec3 position = glm::vec3(0.0f);
    uint32_t  kind = 0u;

    glm::vec3 color = glm::vec3(1.0f);
    float     intensity = 1.0f;

    glm::vec3 spotDir = glm::vec3(0.0f, 0.0f, -1.0f);
    float     innerCos = 0.0f;
    float     outerCos = 0.0f;

    /// Near plane of this light's shadow view (cube faces and the spot slice).
    /// One constant for every light: it is a projection detail, not an authored
    /// property of the lamp.
    float nearPlane = 0.1f;
    /// How far the light reaches. Separate from the shadow map: the map's depth
    /// range and the question of whether this light has one live in its shadow
    /// record, never in this range.
    float range = 100.0f;

    SceneLightShadow shadow{};
    /// Authored per light: whether this lamp may cast a shadow at all. The
    /// View's budget then picks among these; the flag is what makes "which
    /// lamp casts" a level decision instead of an order artifact.
    bool bCastsShadow = true;
};

/// The point lights one View's shadow budget renders this frame, in a stable
/// order. The entry names the light's index in this View's `lightInstances`,
/// so the shadow pass never depends on the order lights happened to reach the
/// frame in, and the lighting pass keeps indexing the cube array by that same
/// index.
template <uint32_t Capacity>
struct LightShadowSelection
{
    static constexpr uint32_t       kCapacity = Capacity;
    std::array<uint32_t, kCapacity> lightInstanceIndices{};
    uint32_t                        count = 0;

    [[nodiscard]] bool empty() const { return count == 0; }

    [[nodiscard]] bool contains(uint32_t lightInstanceIndex) const
    {
        for (uint32_t slot = 0; slot < count; ++slot) {
            if (lightInstanceIndices[slot] == lightInstanceIndex) {
                return true;
            }
        }
        return false;
    }
};

using PointShadowSelection = LightShadowSelection<MAX_POINT_LIGHTS>;
/// A spot takes one 2D slice instead of a cube, so its budget is its own: a
/// spot never competes with an omni light for a cube slot.
using SpotShadowSelection = LightShadowSelection<MAX_SPOT_LIGHT_SHADOWS>;

/// Scene-level render data that can be shared by multiple camera views in the
/// same frame. Camera and shadow state belongs to ViewRenderData below.
struct SceneSnapshot
{
    bool                                                     bHasDirectionalLight = false;
    SceneDirectionalLightData                                directionalLightSource;
    /// The scene's point lights, as many as the scene has: the deferred path
    /// uploads them to a storage buffer sized by the actual count, so there is
    /// no compile-time cap to hit (see LightPass.slang's uPointLights). The
    /// shadow budget picks the first `maxShadowedPointLights` of these.
    std::vector<SceneLightInstanceData>                        lightInstances;

    RenderMeshClassDrawBuckets drawBuckets;
    std::vector<RenderSkinningPalette> skinningPalettes;
    /// Authored scene sprites (Sprite2DComponent), extracted once for this
    /// Scene+revision and shared by every View.
    std::vector<WorldSpriteCandidate> worldSprites;

    void clearScene()
    {
        bHasDirectionalLight = false;
        directionalLightSource = {};
        lightInstances.clear();
        drawBuckets.clear();
        skinningPalettes.clear();
        worldSprites.clear();
    }
};

} // namespace ya

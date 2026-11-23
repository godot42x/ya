#include "GameRuntime/Render/RenderFrameExtractor.h"

#include "Scene2D/SpriteDrawOrder.h"
#include "Scene/Serialization/PrefabInstance.h"

#include "Render3D/Material/PBRMaterial.h"
#include "Render3D/Material/PhongMaterial.h"
#include "Render3D/Material/SimpleMaterial.h"
#include "Render3D/Material/UnlitMaterial.h"
#include "Render3D/EnvironmentLighting/EnvironmentLightingProcessor.h"
#include "Render3D/Terrain/TerrainProcessor.h"

#include "ECS/Systems/Components/CameraComponent.h"
#include "ECS/Systems/Components/DirectionalLightComponent.h"
#include "ECS/Component/2D/BillboardComponent.h"
#include "Scene2D/Sprite2DComponent.h"
#include "Scene2D/TilemapComponent.h"
#include "Scene2D/Text2DComponent.h"
#include "Scene2D/ParticleEmitterComponent.h"
#include "Render3D/Common/TilemapExtraction.h"
#include "Render3D/Common/Text2DExtraction.h"
#include "Render3D/Common/ParticleExtraction.h"
#include "Render/Resources/FontManager.h"
#include "RHI/Backend/TextureLibrary.h"
#include "ECS/Component/Mesh/MeshRendererComponent.h"
#include "ECS/Component/Mesh/SkinnedMeshRendererComponent.h"
#include "Render3D/Services/MaterialRuntimeCache.h"
#include "ECS/Systems/Components/PointLightComponent.h"
#include "ECS/Systems/Components/SpotLightComponent.h"
#include "ECS/Systems/AnimatorComponent.h"
#include "ECS/Systems/Components/TerrainComponent.h"
#include "Scene3D/TransformComponent.h"
#include "Scene3D/CompanionRegistry.h"
#include "ECS/Systems/TransformSystem.h"
#include "GameRuntime/Render/SceneCameraQuery.h"
#include "Scene/Core/Scene.h"
#include "Render/Adapters/Companion/CompanionManager.h"
#include "Render/Resources/TextureSlotBinding.h"
#include "Render3D/Shadow/Common/DirectionalShadowMath.h"
#include "Render3D/Shadow/Common/PointShadowSelection.h"
#include "Render3D/Shadow/Common/SpotShadowMath.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <utility>

namespace ya
{

namespace
{

std::vector<RenderDrawItem>* drawItemsFor(EMaterialBucket bucket, RenderShadingDrawBuckets& buckets)
{
    switch (bucket) {
        case EMaterialBucket::PBR:
            return &buckets.pbrDrawItems;
        case EMaterialBucket::Phong:
            return &buckets.phongDrawItems;
        case EMaterialBucket::Unlit:
            return &buckets.unlitDrawItems;
        case EMaterialBucket::None:
            break;
    }
    return nullptr;
}

glm::vec3 resolveDirectionalVector(TransformComponent* transform, const glm::vec3& fallbackDirection)
{
    if (transform) {
        TransformSystem::computeWorldMatrix(transform);
        const glm::vec3 forward = transform->getForward();
        if (glm::length2(forward) > std::numeric_limits<float>::epsilon()) {
            return glm::normalize(forward);
        }
    }

    if (glm::length2(fallbackDirection) > std::numeric_limits<float>::epsilon()) {
        return glm::normalize(fallbackDirection);
    }

    return glm::vec3(0.0f, 0.0f, -1.0f);
}

glm::mat4 buildStableDirectionalShadowViewProjection(const glm::vec3& lightDirection,
                                                     const glm::vec3& cameraPosition,
                                                     const glm::mat4& cameraView,
                                                     float            shadowDistance,
                                                     uint32_t         shadowResolution)
{
    const float distance     = std::max(shadowDistance, 1.0f);
    const float radius       = distance;
    const float nearPlane    = 0.1f;
    const float farPlane     = std::max(distance * 4.0f, nearPlane + 1.0f);
    const float texelWorld   = (radius * 2.0f) / static_cast<float>(std::max(1u, shadowResolution));

    const glm::mat4 invView        = glm::inverse(cameraView);
    const glm::vec3 cameraForward  = glm::normalize(glm::vec3(invView * glm::vec4(0, 0, -1, 0)));
    const glm::vec3 focusCenter    = cameraPosition + cameraForward * (distance * 0.5f);
    const glm::vec3 worldUp        = std::abs(glm::dot(lightDirection, glm::vec3(0, 1, 0))) > 0.98f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
    const glm::vec3 lightPosition  = focusCenter - lightDirection * (distance * 2.0f);

    glm::mat4 view = FMath::lookAt(lightPosition, focusCenter, worldUp);

    // Snap the shadow anchor in light space to texel units so camera motion does not shimmer.
    const glm::vec3 centerLightSpace = glm::vec3(view * glm::vec4(focusCenter, 1.0f));
    const glm::vec2 snappedXY        = glm::floor(glm::vec2(centerLightSpace) / texelWorld) * texelWorld;
    const glm::vec3 snapOffset       = glm::vec3(snappedXY - glm::vec2(centerLightSpace), 0.0f);
    view                             = glm::translate(glm::mat4(1.0f), snapOffset) * view;

    const glm::mat4 projection = FMath::orthographic(-radius, radius, -radius, radius, nearPlane, farPlane);
    return projection * view;
}

glm::mat4 buildDirectionalShadowViewProjection(const glm::vec3& lightDirection,
                                               const glm::vec3& cameraPosition,
                                               const glm::mat4& cameraView,
                                               const ShadowSettings& shadowSettings)
{
    if (shadowSettings.directionalStableFit) {
        return buildStableDirectionalShadowViewProjection(lightDirection,
                                                          cameraPosition,
                                                          cameraView,
                                                          shadowSettings.directionalDistance,
                                                          shadowSettings.resolution);
    }

    const float distance         = std::max(shadowSettings.directionalDistance, 1.0f);
    const glm::mat4 invView      = glm::inverse(cameraView);
    const glm::vec3 cameraForward = glm::normalize(glm::vec3(invView * glm::vec4(0, 0, -1, 0)));
    const glm::vec3 focusCenter  = cameraPosition + cameraForward * (distance * 0.5f);
    const glm::vec3 worldUp      = std::abs(glm::dot(lightDirection, glm::vec3(0, 1, 0))) > 0.98f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
    const glm::vec3 lightPosition = focusCenter - lightDirection * (distance * 2.0f);
    const glm::mat4 view         = FMath::lookAt(lightPosition, focusCenter, worldUp);
    const glm::mat4 projection   = FMath::orthographic(-distance, distance, -distance, distance, 0.1f, std::max(distance * 4.0f, 1.1f));
    return projection * view;
}

/// View visibility is policy, not component state: authored content keeps the
/// `Game` default while a generated companion takes the feature set and host
/// declared for its host component. Only companions pay the lookup.
void tagCompanionFeatures(Scene*           scene,
                          entt::registry&  reg,
                          entt::entity     entity,
                          FRenderFeatureMask& features,
                          uint32_t&        hostEntityId)
{
    if (!reg.all_of<CompanionInstanceComponent>(entity)) {
        return;
    }

    Entity* owner = scene ? scene->getEntityByEnttID(entity) : nullptr;
    if (!owner || !owner->isValid()) {
        return;
    }

    features     = CompanionManager::featureMaskOf(*owner);
    hostEntityId = CompanionManager::hostEntityIdOf(*owner);
}

} // namespace

void RenderFrameExtractor::extractSceneSnapshot(const SceneExtractInput& input, SceneSnapshot& outSnapshot)
{
    outSnapshot.clearScene();
    outSnapshot.bHasDirectionalLight = false;
    outSnapshot.lightInstances.clear();

    if (!input.scene) {
        return;
    }

    auto& registry = input.scene->getRegistry();
    extractSceneLights(registry, outSnapshot);
    extractSprites(input.scene, registry, outSnapshot);
    extractTilemaps(input.scene, registry, outSnapshot);
    extractText2D(input.scene, registry, outSnapshot);
    extractParticles(input.scene, registry, outSnapshot);
    // Texel grid of the primary camera. Zoom is per view and is applied when
    // that view snaps its eye; this grid is the one every integer zoom shares.
    float texelStep = 0.0f;
    if (Entity* camera = findPrimaryCamera(*input.scene)) {
        if (const auto* component = camera->getComponent<CameraComponent>();
            component && component->_pixelPerfect && component->_pixelsPerUnit > 0.0f) {
            texelStep = 1.0f / component->_pixelsPerUnit;
        }
    }
    snapSpriteCandidatesToTexelGrid(outSnapshot.worldSprites, texelStep);
    // The painter key does not depend on the camera, so the shared snapshot
    // is already in draw order. Each view filters it and sorts again with the
    // same comparison.
    std::stable_sort(outSnapshot.worldSprites.begin(), outSnapshot.worldSprites.end(),
                     [](const WorldSpriteCandidate& lhs, const WorldSpriteCandidate& rhs) {
                         return spriteDrawsBefore(lhs.drawKey, rhs.drawKey);
                     });
    auto drawCtx = DrawItemExtractionContext{
        .registry         = &registry,
        .sceneSnapshot    = &outSnapshot,
        .scene            = input.scene,
        .terrainProcessor = input.terrainProcessor,
    };
    extractDrawItems(drawCtx);
}

WorldSpriteCandidate RenderFrameExtractor::buildSpriteCandidate(const glm::mat4&         world,
                                                               const Sprite2DComponent& sprite,
                                                               uint32_t                 entityId)
{
    WorldSpriteCandidate candidate{};
    // The quad is the entity's local XY rectangle scaled by the authored size,
    // so the world axes carry rotation, scale and size together. The pivot
    // sits on the entity; `worldCenter` is the quad's centre.
    candidate.axisX = glm::vec3(world[0]) * sprite.size.x;
    candidate.axisY = glm::vec3(world[1]) * sprite.size.y;
    const glm::vec2 centerOffset = spriteQuadCenterOffset(sprite);
    candidate.worldCenter = glm::vec3(world[3])
                          + glm::vec3(world[0]) * centerOffset.x
                          + glm::vec3(world[1]) * centerOffset.y;
    candidate.uvRect = sprite.uvRect;
    if (sprite.bFlipU) {
        std::swap(candidate.uvRect.x, candidate.uvRect.z);
    }
    if (sprite.bFlipV) {
        std::swap(candidate.uvRect.y, candidate.uvRect.w);
    }
    candidate.tint = sprite.tint;
    // Only a slot that named a texture resolves to one: an unnamed slot must not
    // ask the texture library for its white stand-in, which is the same "no
    // substitute image" rule `spriteIsDrawable` applies one layer up.
    if (sprite.image.hasPath()) {
        candidate.texture = slotToTextureBinding(sprite.image);
    }
    candidate.sortPointY = glm::vec3(world[3]).y;
    candidate.drawKey    = makeSpriteDrawKey(sprite.layer, sprite.bYSort, candidate.sortPointY,
                                             sprite.sortOrder, entityId, 0);
    return candidate;
}

void RenderFrameExtractor::snapSpriteCandidatesToTexelGrid(std::vector<WorldSpriteCandidate>& sprites, float texelStep)
{
    const bool bSnap = texelStep > 0.0f;
    for (WorldSpriteCandidate& sprite : sprites) {
        // Text opts out (bSnapToTexelGrid): its glyph positions come from a
        // layout engine measured in font-raster pixels, so rounding each glyph
        // onto the tilemap's texel grid quantizes the advances and baselines
        // into uneven spacing. Sprites and tiles are authored on that grid and
        // keep the per-object snap.
        if (bSnap && sprite.bSnapToTexelGrid) {
            sprite.worldCenter = snapWorldXY(sprite.worldCenter, texelStep, 0.0f, 0.0f);
            sprite.sortPointY  = snapWorldXY(glm::vec3(0.0f, sprite.sortPointY, 0.0f), texelStep, 0.0f, 0.0f).y;
        }
        sprite.drawKey.yKey = sprite.drawKey.ySortRank != 0 ? -sprite.sortPointY : 0.0f;
    }
}

void RenderFrameExtractor::extractSprites(Scene* scene, entt::registry& reg, SceneSnapshot& out)
{
    for (const auto& [entity, sprite, transform] : reg.view<Sprite2DComponent, TransformComponent>().each()) {
        // Unset, loading and failed textures are not drawn, and there is no
        // substitute image: the component owns that rule, and this is the only
        // place a sprite becomes a draw candidate.
        if (!spriteIsDrawable(sprite)) {
            continue;
        }
        if (sprite.size.x <= 0.0f || sprite.size.y <= 0.0f) {
            continue;
        }

        TransformSystem::computeWorldMatrix(&transform);
        WorldSpriteCandidate candidate =
            buildSpriteCandidate(transform.getTransform(), sprite, static_cast<uint32_t>(entity));
        tagCompanionFeatures(scene, reg, entity, candidate.features, candidate.hostEntityId);
        out.worldSprites.push_back(std::move(candidate));
    }
}

void RenderFrameExtractor::extractTilemaps(Scene* scene, entt::registry& reg, SceneSnapshot& out)
{
    for (const auto& [entity, tilemap, transform] : reg.view<TilemapComponent, TransformComponent>().each()) {
        // Same "no substitute image" rule as sprites: an unloadable tileset
        // or a still-loading atlas yields no candidates, never placeholders.
        if (!tilemap.isValid() || !tilemap.tileset.isLoaded()) {
            continue;
        }
        const Tileset* tileset = tilemap.tileset.get();
        if (!tileset || !tileset->atlas.isLoaded()) {
            continue;
        }
        const Texture* atlasTexture = tileset->atlas.get();
        if (!atlasTexture || atlasTexture->getWidth() == 0 || atlasTexture->getHeight() == 0) {
            continue;
        }

        TransformSystem::computeWorldMatrix(&transform);
        // The document owns only the texture reference; the render-facing slot
        // is built here with default sampler/UV state.
        TextureSlot atlasSlot;
        atlasSlot.textureRef = tileset->atlas;
        const TextureBinding binding = slotToTextureBinding(atlasSlot);
        const size_t first = out.worldSprites.size();
        appendTilemapCandidates(TilemapExtractionInput{
            .map           = &tilemap,
            .tileset       = tileset,
            .world         = transform.getTransform(),
            .entityId      = static_cast<uint32_t>(entity),
            .atlas         = &binding,
            .textureWidth  = atlasTexture->getWidth(),
            .textureHeight = atlasTexture->getHeight(),
        },
                                out.worldSprites);
        for (size_t index = first; index < out.worldSprites.size(); ++index) {
            tagCompanionFeatures(scene, reg, entity, out.worldSprites[index].features,
                                 out.worldSprites[index].hostEntityId);
        }
    }
}

void RenderFrameExtractor::extractText2D(Scene* scene, entt::registry& reg, SceneSnapshot& out)
{
    // Only a scene that actually has world text pays for the font lookup.
    FontManager* fonts = FontManager::get();
    if (!fonts) {
        return;
    }
    // The glyph atlas is rasterized at the component's `fontPixelSize` and the
    // layout is then scaled down onto the world quad. That is deliberate: a
    // label is authored at a readable size (32px here) and drawn at whatever
    // world height its line occupies, so a small label keeps the crispness of
    // its authored raster instead of being re-rasterized into a mush of thin
    // strokes. (The GUI path behaves the same way: its `planTextRaster` picks a
    // raster near the device size and the run draws 1:1 — but a UI font is
    // authored AT its device size, while a world label is authored in world
    // units and only lands on pixels after the camera transform.)
    for (const auto& [entity, text, transform] : reg.view<Text2DComponent, TransformComponent>().each()) {
        if (!text.bVisible || text.text.empty()) {
            continue;
        }
        const FName family = text.font.empty() ? FName(DEFAULT_RUNTIME_FONT_NAME) : FName(text.font);
        std::shared_ptr<Font> font = fonts->getFont(family, text.fontPixelSize);
        if (!font || font->characters.empty()) {
            continue;
        }
        // Queue glyphs the atlas is missing: they land at the next flush and
        // draw from the following frame, so a fresh string's first frame is
        // skipped rather than drawn as substitute glyphs.
        fonts->requestGlyphs(*font, text.text);
        if (!fontHasAnyGlyph(*font, text.text)) {
            continue;
        }
        TransformSystem::computeWorldMatrix(&transform);
        const size_t first = out.worldSprites.size();
        appendText2DCandidates(Text2DExtractionInput{
            .component = &text,
            .font      = font.get(),
            // The glyph atlas declares its own sampler category, the same way
            // a sprite slot does: SDF pages want linear, bitmap pages nearest.
            .resolveSampler = [](const Texture& page) -> Ptr<Sampler> {
                const EFilter::T filter =
                    page.getSamplerCategory() == ESamplerCategory::ClampLinear ? EFilter::Linear : EFilter::Nearest;
                return TextureLibrary::get().getSampler(filter, ESamplerAddressMode::ClampToEdge);
            },
            .world           = transform.getTransform(),
            .entityId        = static_cast<uint32_t>(entity),
            .lineWorldHeight = text.size,
        },
                               out.worldSprites);
        for (size_t index = first; index < out.worldSprites.size(); ++index) {
            tagCompanionFeatures(scene, reg, entity, out.worldSprites[index].features,
                                 out.worldSprites[index].hostEntityId);
        }
    }
}

void RenderFrameExtractor::extractParticles(Scene* scene, entt::registry& reg, SceneSnapshot& out)
{
    for (const auto& [entity, emitter, transform] : reg.view<ParticleEmitterComponent, TransformComponent>().each()) {
        if (emitter._particles.empty()) {
            continue;
        }
        // Same "no substitute image" rule as a sprite: an unset or still-loading
        // particle texture yields no candidates, never a placeholder.
        if (!emitter.image.hasPath() || !emitter.image.textureRef.isLoaded()) {
            continue;
        }
        const TextureBinding binding = slotToTextureBinding(emitter.image);
        if (!binding.isValid()) {
            continue;
        }
        TransformSystem::computeWorldMatrix(&transform);
        const size_t first = out.worldSprites.size();
        appendParticleCandidates(ParticleExtractionInput{
            .emitter  = &emitter,
            .world    = transform.getTransform(),
            .entityId = static_cast<uint32_t>(entity),
            .atlas    = &binding,
        },
                                 out.worldSprites);
        for (size_t index = first; index < out.worldSprites.size(); ++index) {
            tagCompanionFeatures(scene, reg, entity, out.worldSprites[index].features,
                                 out.worldSprites[index].hostEntityId);
        }
    }
}

void RenderFrameExtractor::prepareView(const ViewPrepareInput& input,
                                       std::shared_ptr<const SceneSnapshot> sceneSnapshot,
                                       ViewRenderData& outFrame)
{
    outFrame.clear();
    if (!sceneSnapshot) {
        return;
    }

    outFrame.sceneSnapshot = std::move(sceneSnapshot);
    outFrame.viewFeatures  = input.viewFeatures;
    const auto bindBucket = [&](const std::vector<RenderDrawItem>& source, ViewDrawBucket& target)
    {
        target.source = &source;
        target.order.clear();
        target.order.reserve(source.size());
        for (uint32_t index = 0; index < source.size(); ++index) {
            const RenderDrawItem& item = source[index];

            // One gate for every consumer of a view's buckets: GBuffer,
            // Forward, shadow and the entity-id pick pass all read
            // frameData.drawBuckets, so this is the single place view
            // visibility is decided.
            if (!rendersFeature(item.features, input.viewFeatures)) {
                continue;
            }

            // A camera preview view must not draw the body of the camera it is
            // rendering through. A companion reports its host, because the
            // generated mesh is its own entity -- the host handle is what the
            // view owns.
            if (input.viewOwner != entt::null &&
                item.hostEntityId != 0 &&
                item.hostEntityId == static_cast<uint32_t>(input.viewOwner)) {
                continue;
            }
            target.order.push_back(index);
        }
    };
    const auto bindBuckets = [&](const RenderShadingDrawBuckets& source, ViewShadingDrawBuckets& target)
    {
        bindBucket(source.pbrDrawItems, target.pbrDrawItems);
        bindBucket(source.phongDrawItems, target.phongDrawItems);
        bindBucket(source.unlitDrawItems, target.unlitDrawItems);
        bindBucket(source.simpleDrawItems, target.simpleDrawItems);
        bindBucket(source.fallbackDrawItems, target.fallbackDrawItems);
    };
    bindBuckets(outFrame.sceneSnapshot->drawBuckets.staticMeshes, outFrame.drawBuckets.staticMeshes);
    bindBuckets(outFrame.sceneSnapshot->drawBuckets.skinnedMeshes, outFrame.drawBuckets.skinnedMeshes);

    // Sprites pass the same two gates as mesh candidates: what the component
    // declares it belongs to, and whether this View is allowed to see the
    // entity it came from.
    const auto& spriteSource = outFrame.sceneSnapshot->worldSprites;
    outFrame.worldSprites.source = &spriteSource;
    outFrame.worldSprites.order.clear();
    outFrame.worldSprites.order.reserve(spriteSource.size());
    for (uint32_t index = 0; index < spriteSource.size(); ++index) {
        const WorldSpriteCandidate& sprite = spriteSource[index];
        if (!rendersFeature(sprite.features, input.viewFeatures)) {
            continue;
        }
        if (input.viewOwner != entt::null &&
            sprite.hostEntityId != 0 &&
            sprite.hostEntityId == static_cast<uint32_t>(input.viewOwner)) {
            continue;
        }
        outFrame.worldSprites.order.push_back(index);
    }

    // The View owns its copy: the scene's list is shared and immutable, while
    // the selection below writes this View's shadow records into the copy.
    outFrame.lightInstances = outFrame.sceneSnapshot->lightInstances;
    outFrame.numLightInstances = static_cast<uint32_t>(outFrame.lightInstances.size());

    // Which lights cast is this View's decision, made here once: authored
    // casters in the scene's key order, capped by the View's shadow budget.
    // The shadow pass and the light buffer both read this one answer. Omni and
    // spot lights are both eligible: a spot casts through the same cube its
    // light index owns, which is correct but six faces where one slice would
    // do (the slice layout is a later step).
    const ShadowSettings defaultShadowSettings = ShadowSettings::fromQuality(EShadowQuality::Medium);
    const ShadowSettings& shadowSettings = input.shadowSettings ? *input.shadowSettings : defaultShadowSettings;
    std::vector<PointShadowCandidate> shadowCandidates;
    shadowCandidates.reserve(outFrame.sceneSnapshot->lightInstances.size());
    for (uint32_t index = 0; index < outFrame.sceneSnapshot->lightInstances.size(); ++index) {
        // A cube slot belongs to a light index (layers lightIndex*6..), so only
        // the first MAX_POINT_LIGHTS lights can cast at all; a scene with more
        // lights keeps shading the rest, unshadowed.
        if (index >= MAX_POINT_LIGHTS) {
            break;
        }
        const SceneLightInstanceData& instance = outFrame.sceneSnapshot->lightInstances[index];
        // Spots have their own slices; letting them hold a cube slot would both
        // steal a slot from an omni light and render six faces nothing samples.
        if (instance.kind != 0u) {
            continue;
        }
        shadowCandidates.push_back(PointShadowCandidate{
            .lightInstanceIndex = index,
            .stableKey          = index,
            .bCastsShadow       = instance.bCastsShadow,
        });
    }
    outFrame.shadowedPointLights =
        selectShadowedPointLights(shadowCandidates, shadowSettings.getEffectivePointLightCount());
    for (uint32_t slot = 0; slot < outFrame.shadowedPointLights.count; ++slot) {
        // The cube array is indexed by the light's own index, so the selected
        // cube and the light's record cannot drift apart.
        const uint32_t lightIndex = outFrame.shadowedPointLights.lightInstanceIndices[slot];
        outFrame.lightInstances[lightIndex].shadow.mapIndex = static_cast<int32_t>(lightIndex);
    }

    // Spots take one slice each, so they have their own budget. The budget is
    // the engine limit today; it becomes a setting with the slice pass.
    std::vector<PointShadowCandidate> spotCandidates;
    spotCandidates.reserve(outFrame.sceneSnapshot->lightInstances.size());
    for (uint32_t index = 0; index < outFrame.sceneSnapshot->lightInstances.size(); ++index) {
        spotCandidates.push_back(PointShadowCandidate{
            .lightInstanceIndex = index,
            .stableKey          = index,
            .bCastsShadow       = outFrame.sceneSnapshot->lightInstances[index].bCastsShadow,
            .kind               = outFrame.sceneSnapshot->lightInstances[index].kind,
        });
    }
    outFrame.shadowedSpots = selectShadowedLights<MAX_SPOT_LIGHT_SHADOWS>(spotCandidates, MAX_SPOT_LIGHT_SHADOWS, 1u);
    for (uint32_t slot = 0; slot < outFrame.shadowedSpots.count; ++slot) {
        SceneLightInstanceData& spot = outFrame.lightInstances[outFrame.shadowedSpots.lightInstanceIndices[slot]];
        const float outerAngle = glm::degrees(std::acos(std::clamp(spot.outerCos, -1.0f, 1.0f)));
        outFrame.spotShadowMatrices[slot] =
            SpotShadowMath::buildView(spot.position, spot.spotDir, outerAngle, spot.nearPlane, spot.range).viewProjection;
        // Written once, here: the lighting pass reads the record and never
        // re-derives which slice this light owns.
        spot.shadow.viewProjection = outFrame.spotShadowMatrices[slot];
        spot.shadow.mapIndex       = static_cast<int32_t>(slot);
    }

    outFrame.directionalLight.direction = outFrame.sceneSnapshot->directionalLightSource.direction;
    outFrame.directionalLight.color     = outFrame.sceneSnapshot->directionalLightSource.color;
    outFrame.directionalLight.intensity = outFrame.sceneSnapshot->directionalLightSource.intensity;
    extractCamera(input, outFrame);
    prepareViewLights(input, outFrame);
    sortViewBuckets(outFrame.cameraPos, outFrame);
}

void RenderFrameExtractor::extractCamera(const ViewPrepareInput& input, ViewRenderData& out)
{
    out.view           = input.view;
    out.projection     = input.projection;
    out.viewProjection = input.viewProjection;
    out.cameraPos      = input.cameraPos;
    out.viewExtent = input.viewExtent;
    out.viewOwner      = input.viewOwner;
}

void RenderFrameExtractor::extractSceneLights(entt::registry& reg, SceneSnapshot& out)
{
    // Directional light (take the first one with a transform)
    out.bHasDirectionalLight = false;
    for (const auto& [e, dlc, tc] : reg.view<DirectionalLightComponent, TransformComponent>().each()) {
        auto& dl                 = out.directionalLightSource;
        dl.direction             = resolveDirectionalVector(&tc, dlc._direction);
        dl.color                 = dlc._color;
        dl.intensity             = dlc.intensity;
        out.bHasDirectionalLight = true;
        break;
    }

    // Fallback: directional light without transform
    if (!out.bHasDirectionalLight) {
        for (const auto& [e, dlc] : reg.view<DirectionalLightComponent>().each()) {
            auto& dl                 = out.directionalLightSource;
            dl.direction             = resolveDirectionalVector(nullptr, dlc._direction);
            dl.color                 = dlc._color;
            dl.intensity             = dlc.intensity;
            out.bHasDirectionalLight = true;
            break;
        }
    }

    // Point lights: every light the scene has -- the deferred path uploads
    // them to a count-sized storage buffer, so there is no cap to break here.
    // The scene's own key order (entity id) is what makes a View's shadow
    // selection, and the lighting buffer, the same lights every frame.
    struct ExtractedLight
    {
        uint32_t               entityId = 0;
        SceneLightInstanceData data{};
    };
    std::vector<ExtractedLight> lights;
    // One entry per light entity, both kinds in one list: kind is the type the
    // entity carries, and the list order is the scene key order either way.
    for (const auto& [e, plc, tc] : reg.view<PointLightComponent, TransformComponent>().each()) {
        auto& entry    = lights.emplace_back();
        entry.entityId = static_cast<uint32_t>(e);
        auto& pl       = entry.data;
        pl.kind        = 0u;
        pl.position    = tc._position;
        pl.spotDir     = tc.getForward();
        pl.range       = plc.farPlane;
        pl.color       = plc.color;
        pl.intensity   = plc.intensity;
        pl.bCastsShadow = plc.bCastShadow;
    }
    for (const auto& [e, slc, tc] : reg.view<SpotLightComponent, TransformComponent>().each()) {
        auto& entry    = lights.emplace_back();
        entry.entityId = static_cast<uint32_t>(e);
        auto& pl       = entry.data;
        pl.kind        = 1u;
        pl.position    = tc._position;
        pl.spotDir     = tc.getForward();
        pl.innerCos    = glm::cos(glm::radians(slc._innerConeAngle));
        pl.outerCos    = glm::cos(glm::radians(slc._outerConeAngle));
        pl.range       = slc.farPlane;
        pl.color       = slc.color;
        pl.intensity   = slc.intensity;
        pl.bCastsShadow = slc.bCastShadow;
    }
    std::sort(lights.begin(), lights.end(), [](const ExtractedLight& a, const ExtractedLight& b) {
        return a.entityId < b.entityId;
    });
    out.lightInstances.clear();
    out.lightInstances.reserve(lights.size());
    for (const ExtractedLight& light : lights) {
        out.lightInstances.push_back(light.data);
    }
}

void RenderFrameExtractor::prepareViewLights(const ViewPrepareInput& input, ViewRenderData& out)
{
    if (!out.sceneSnapshot || !out.sceneSnapshot->bHasDirectionalLight) {
        return;
    }

    const ShadowSettings defaultShadowSettings = ShadowSettings::fromQuality(EShadowQuality::Medium);
    const ShadowSettings& shadowSettings = input.shadowSettings ? *input.shadowSettings : defaultShadowSettings;
    auto& light = out.directionalLight;
    light.viewProjection = buildDirectionalShadowViewProjection(
        light.direction, input.cameraPos, input.view, shadowSettings);
    light.cascadeViewProjections[0] = light.viewProjection;
    light.cascadeSplits[0] = shadowSettings.directionalDistance;
    light.cascadeCount = 1;

    const uint32_t cascadeCount = shadowSettings.getEffectiveDirectionalCascadeCount();
    if (cascadeCount > 1) {
        const auto cascades = DirectionalShadowMath::buildCascades(
            light.direction, input.view, input.projection, shadowSettings.directionalDistance,
            shadowSettings.resolution, cascadeCount, shadowSettings.directionalStableFit,
            shadowSettings.directionalCascadeSplitRatios, shadowSettings.directionalDepthRangeMultiplier);
        light.cascadeViewProjections = cascades.viewProjections;
        light.cascadeSplits = cascades.splits;
        light.cascadeCount = cascades.count;
    }
    light.projection = glm::mat4(1.0f);
    light.view = light.viewProjection;
}

int32_t RenderFrameExtractor::registerSkinningPalette(DrawItemExtractionContext& ctx,
                                                      entt::entity               entity,
                                                      Mesh*                      mesh)
{
    if (!ctx.registry || !ctx.sceneSnapshot || !mesh || !mesh->hasSkinningVertexBuffer()) {
        return -1;
    }

    // The authored prefab path owns AnimatorComponent on the skinned node, or on
    // the prefab root the node points at.
    AnimatorComponent* animator = ctx.registry->try_get<AnimatorComponent>(entity);
    if (animator == nullptr && ctx.scene != nullptr) {
        if (const auto* marker = ctx.registry->try_get<PrefabNodeComponent>(entity);
            marker != nullptr && marker->instanceRoot != 0) {
            if (Entity* root = ctx.scene->getEntityByUUID(marker->instanceRoot); root != nullptr) {
                animator = root->getComponent<AnimatorComponent>();
            }
        }
    }

    const SkeletonPose* posePtr = nullptr;
    int32_t             cached  = -1;
    if (animator != nullptr) {
        if (!animator->resolveSkeleton() || animator->resolveClip() == nullptr) return -1;
        if (auto it = ctx.animatorPaletteCache.find(animator); it != ctx.animatorPaletteCache.end()) {
            cached = it->second;
        }
        posePtr = &animator->_pose;
    }
    if (cached >= 0) {
        return cached;
    }
    if (posePtr == nullptr) {
        return -1;
    }

    const auto& pose = *posePtr;
    if (pose.boneMatrices.empty()) {
        return -1;
    }

    auto& palette = ctx.sceneSnapshot->skinningPalettes.emplace_back();
    YA_CORE_ASSERT(pose.boneMatrices.size() <= palette.boneMatrices.size(), "Exceed max bone size");
    const uint32_t boneCount = pose.boneMatrices.size();

    for (uint32_t boneIndex = 0; boneIndex < boneCount; ++boneIndex) {
        palette.boneMatrices[boneIndex] = pose.boneMatrices[boneIndex];
    }

    const int32_t paletteIndex = static_cast<int32_t>(ctx.sceneSnapshot->skinningPalettes.size() - 1);
    ctx.animatorPaletteCache.emplace(animator, paletteIndex);
    return paletteIndex;
}

void RenderFrameExtractor::extractDrawItems(DrawItemExtractionContext& ctx)
{
    auto&      reg            = *ctx.registry;
    auto&      out            = *ctx.sceneSnapshot;
    auto&      staticBuckets  = out.drawBuckets.staticMeshes;
    auto&      skinnedBuckets = out.drawBuckets.skinnedMeshes;

    // View visibility is policy, not component state: authored content keeps
    // the `Game` default while a generated companion takes the feature set and
    // host declared for its host component. Only companions pay the lookup.
    const auto tagCompanion = [&](RenderDrawItem& item, entt::entity entity)
    {
        tagCompanionFeatures(ctx.scene, reg, entity, item.features, item.hostEntityId);
    };


    // Terrain draw items: mesh lives in the terrain processor runtime state,
    // not on the component. The single material slot is bound through
    // MaterialRuntimeCache (shared asset table / private in-place instance).
    if (ctx.terrainProcessor && ctx.scene) {
        for (const auto& [e, terrain, tc] : reg.view<TerrainComponent, TransformComponent>().each()) {
            auto* mesh = ctx.terrainProcessor->getTerrainMesh(*ctx.scene, e);
            if (!mesh) continue;

            if (terrain.material.isEmpty()) {
                staticBuckets.fallbackDrawItems.push_back(RenderDrawItem{
                    .worldMatrix          = tc.getTransform(),
                    .mesh                 = mesh,
                    .material             = nullptr,
                    .materialIndex        = 0,
                    .entityId             = static_cast<uint32_t>(e),
                    .sortKey              = 0.0f,
                    .skinningPaletteIndex = registerSkinningPalette(ctx, e, mesh),
                });
                tagCompanion(staticBuckets.fallbackDrawItems.back(), e);
                continue;
            }

            std::string family;
            Material*   material = MaterialRuntimeCache::bindTerrain(*ctx.scene, e, terrain.material, family);
            if (material == nullptr || material->getIndex() < 0) continue;

            std::vector<RenderDrawItem>* target =
                drawItemsFor(material->getMaterialType().bucket, staticBuckets);
            if (target == nullptr) continue;

            target->push_back(RenderDrawItem{
                .worldMatrix          = tc.getTransform(),
                .mesh                 = mesh,
                .material             = material,
                .materialIndex        = static_cast<uint32_t>(material->getIndex()),
                .entityId             = static_cast<uint32_t>(e),
                .sortKey              = 0.0f,
                .skinningPaletteIndex = registerSkinningPalette(ctx, e, mesh),
            });
            tagCompanion(target->back(), e);
        }
    }

    // Authored prefab skinned meshes own their material slots and animator on
    // the same entity. Emit one draw item per primitive/material slot so a
    // multi-primitive glTF mesh does not lose its later materials.
    for (const auto& [e, mc, tc] : reg.view<SkinnedMeshRendererComponent, TransformComponent>().each()) {
        Mesh* mesh = mc.getMesh();
        if (mesh == nullptr) continue;

        (void)MaterialRuntimeCache::bind(mc);
        if (mc.materials.empty()) {
            skinnedBuckets.fallbackDrawItems.push_back(RenderDrawItem{
                .worldMatrix          = tc.getTransform(),
                .mesh                 = mesh,
                .material             = nullptr,
                .materialIndex        = 0,
                .entityId             = static_cast<uint32_t>(e),
                .sortKey              = 0.0f,
                .skinningPaletteIndex = registerSkinningPalette(ctx, e, mesh),
            });
            tagCompanion(skinnedBuckets.fallbackDrawItems.back(), e);
            continue;
        }
        for (std::size_t index = 0; index < mc.materials.size(); ++index) {
            Material* material = mc.getMaterial(index);
            if (material == nullptr || material->getIndex() < 0) {
                continue;
            }
            std::vector<RenderDrawItem>* target =
                drawItemsFor(material->getMaterialType().bucket, skinnedBuckets);
            if (target == nullptr) {
                continue;
            }
            target->push_back(RenderDrawItem{
                .worldMatrix          = tc.getTransform(),
                .mesh                 = mesh,
                .material             = material,
                .materialIndex        = static_cast<uint32_t>(material->getIndex()),
                .entityId             = static_cast<uint32_t>(e),
                .sortKey              = 0.0f,
                .skinningPaletteIndex = registerSkinningPalette(ctx, e, mesh),
            });
            tagCompanion(target->back(), e);
        }
    }

    // P4 authoring path: one MeshRendererComponent carries the mesh identity
    // and an inline/shared material per primitive. Legacy component pairs above
    // remain only for not-yet-migrated content.
    for (const auto& [e, renderer, tc] :
         reg.view<MeshRendererComponent, TransformComponent>().each()) {
        if (!renderer.isMeshResolved() || renderer.getMesh() == nullptr) {
            continue;
        }
        if (renderer.materials.empty()) {
            staticBuckets.fallbackDrawItems.push_back(RenderDrawItem{
                .worldMatrix          = tc.getTransform(),
                .mesh                 = renderer.getMesh(),
                .material             = nullptr,
                .materialIndex        = 0,
                .entityId             = static_cast<uint32_t>(e),
                .sortKey              = 0.0f,
                .skinningPaletteIndex = registerSkinningPalette(ctx, e, renderer.getMesh()),
            });
            tagCompanion(staticBuckets.fallbackDrawItems.back(), e);
            continue;
        }
        (void)MaterialRuntimeCache::bind(renderer);
        for (std::size_t index = 0; index < renderer.materials.size(); ++index) {
            Material* material = renderer.getMaterial(index);
            if (material == nullptr || material->getIndex() < 0) {
                continue;
            }
            std::vector<RenderDrawItem>* target =
                drawItemsFor(material->getMaterialType().bucket, staticBuckets);
            if (target == nullptr) {
                continue;
            }
            target->push_back(RenderDrawItem{
                .worldMatrix          = tc.getTransform(),
                .mesh                 = renderer.getMesh(),
                .material             = material,
                .materialIndex        = static_cast<uint32_t>(material->getIndex()),
                .entityId             = static_cast<uint32_t>(e),
                .sortKey              = 0.0f,
                .skinningPaletteIndex = registerSkinningPalette(ctx, e, renderer.getMesh()),
            });
            tagCompanion(target->back(), e);
        }
    }
}

void RenderFrameExtractor::sortViewBuckets(const glm::vec3& cameraPos, ViewRenderData& out)
{
    const auto distanceToCamera = [&cameraPos](const RenderDrawItem& item)
    {
        return glm::distance2(cameraPos, glm::vec3(item.worldMatrix[3]));
    };

    const auto isBlendItem = [](const RenderDrawItem& item)
    {
        return item.material && item.material->getSurfaceAlphaMode() == ESurfaceAlphaMode::Blend;
    };

    // Stable partition keeps extraction order until the two sorts own each
    // range: opaque by batching, blend by render state -> material -> depth.
    const auto splitBucket = [&](ViewDrawBucket& bucket)
    {
        if (!bucket.source) {
            bucket.opaqueCount = 0;
            return;
        }
        const auto mid = std::stable_partition(
            bucket.order.begin(), bucket.order.end(),
            [&](uint32_t index) { return !isBlendItem((*bucket.source)[index]); });
        bucket.opaqueCount = static_cast<size_t>(mid - bucket.order.begin());
    };

    const auto sortOpaqueBucket = [&](ViewDrawBucket& bucket)
    {
        splitBucket(bucket);
        const auto opaqueEnd = bucket.order.begin() + static_cast<std::ptrdiff_t>(bucket.opaqueCount);
        std::sort(bucket.order.begin(), opaqueEnd, [&](uint32_t lhs, uint32_t rhs)
                  {
                      const auto& a = (*bucket.source)[lhs];
                      const auto& b = (*bucket.source)[rhs];
                      if (a.materialIndex != b.materialIndex) {
                          return a.materialIndex < b.materialIndex;
                      }
                      if (a.mesh != b.mesh) {
                          return a.mesh < b.mesh;
                      }
                      return distanceToCamera(a) < distanceToCamera(b);
                  });
        // Blend surfaces draw far to near so each composites over what is
        // already behind it; sidedness leads so the pass rarely flips cull mode.
        std::sort(opaqueEnd, bucket.order.end(), [&](uint32_t lhs, uint32_t rhs)
                  {
                      const auto& a = (*bucket.source)[lhs];
                      const auto& b = (*bucket.source)[rhs];
                      const bool aSided = a.material && a.material->isDoubleSided();
                      const bool bSided = b.material && b.material->isDoubleSided();
                      if (aSided != bSided) {
                          return !aSided;
                      }
                      if (a.materialIndex != b.materialIndex) {
                          return a.materialIndex < b.materialIndex;
                      }
                      return distanceToCamera(a) > distanceToCamera(b);
                  });
    };

    const auto sortFallbackBucket = [&](ViewDrawBucket& bucket)
    {
        splitBucket(bucket);
        const auto opaqueEnd = bucket.order.begin() + static_cast<std::ptrdiff_t>(bucket.opaqueCount);
        std::sort(bucket.order.begin(), opaqueEnd, [&](uint32_t lhs, uint32_t rhs)
                  {
                      const auto& a = (*bucket.source)[lhs];
                      const auto& b = (*bucket.source)[rhs];
                      if (a.mesh != b.mesh) {
                          return a.mesh < b.mesh;
                      }
                      return distanceToCamera(a) < distanceToCamera(b);
                  });
        std::sort(opaqueEnd, bucket.order.end(), [&](uint32_t lhs, uint32_t rhs)
                  {
                      const auto& a = (*bucket.source)[lhs];
                      const auto& b = (*bucket.source)[rhs];
                      return distanceToCamera(a) > distanceToCamera(b);
                  });
    };

    auto sortBuckets = [&](ViewShadingDrawBuckets& buckets)
    {
        sortOpaqueBucket(buckets.pbrDrawItems);
        sortOpaqueBucket(buckets.phongDrawItems);
        sortOpaqueBucket(buckets.unlitDrawItems);
        sortOpaqueBucket(buckets.simpleDrawItems);
        sortFallbackBucket(buckets.fallbackDrawItems);
    };

    sortBuckets(out.drawBuckets.staticMeshes);
    sortBuckets(out.drawBuckets.skinnedMeshes);


    // Sprites paint in painter order. The key does not use the camera, so two
    // views of one snapshot agree. stable_sort keeps a fully tied pair in the
    // order extraction produced.
    std::stable_sort(out.worldSprites.order.begin(), out.worldSprites.order.end(), [&](uint32_t lhs, uint32_t rhs)
                     {
                         const auto& a = (*out.worldSprites.source)[lhs];
                         const auto& b = (*out.worldSprites.source)[rhs];
                         return spriteDrawsBefore(a.drawKey, b.drawKey);
                     });
}

} // namespace ya

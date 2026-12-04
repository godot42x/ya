#pragma once

#include "Core/Api.h"

#include <entt/entt.hpp>
#include <string>

namespace ya
{

struct Material;
struct MeshRendererComponent;
struct SkinnedMeshRendererComponent;
struct FMaterialSlot;
struct Scene;

/// Binds a MeshRendererComponent's shared/in-place material slots to concrete
/// MaterialFactory instances through the Render3D family encoders.
///
/// Shared assets with the same UUID and effective params share one Material*
/// (same materialIndex) across every entity. In-place materials are per slot.
struct YA_RENDER_3D_API MaterialRuntimeCache
{
    /// Refresh runtime materials in place. Safe to call every frame; unchanged
    /// slots keep their existing Material*. An in-place parameter edit updates
    /// the same Material* instance; only a family/source switch replaces it.
    static bool bind(MeshRendererComponent& renderer);
    static bool bind(SkinnedMeshRendererComponent& renderer);

    /// Bind a TerrainComponent's single material slot. Shared asset slots use the
    /// same per-UUID table as mesh renderers; an in-place slot owns a private
    /// Material* held per (scene, entity) until released. Returns the bound
    /// Material* and writes its family ("pbr" | "phong" | "unlit") to outFamily.
    static Material* bindTerrain(Scene& scene, entt::entity entity, const FMaterialSlot& slot,
                                 std::string& outFamily);
    /// Retire the private terrain Material* for one entity (component removed).
    static void releaseTerrain(Scene& scene, entt::entity entity);
    /// Retire every private terrain Material* belonging to a scene (scene unload).
    /// Keyed by the Scene's address, so a Scene that is already destroyed is
    /// still answerable: a drop pass runs after the unload, never before it.
    static void releaseSceneTerrains(const Scene* scene);

    /// Queue a private (in-place) Material* for frame-safe destruction. Shared
    /// asset materials are owned by the cache and are never retired here.
    static void retirePrivate(Material* material);

    /// Destroy every shared asset Material* and clear the shared table. Called
    /// after the GPU is idle and pipelines are torn down, before the render
    /// backend (and MaterialFactory) goes away.
    static void clearShared();
};

} // namespace ya

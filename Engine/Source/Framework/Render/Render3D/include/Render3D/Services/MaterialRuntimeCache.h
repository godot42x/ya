#pragma once

#include "Core/Api.h"

namespace ya
{

struct Material;
struct MeshRendererComponent;
struct SkinnedMeshRendererComponent;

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

    /// Queue a private (in-place) Material* for frame-safe destruction. Shared
    /// asset materials are owned by the cache and are never retired here.
    static void retirePrivate(Material* material);

    /// Destroy every shared asset Material* and clear the shared table. Called
    /// after the GPU is idle and pipelines are torn down, before the render
    /// backend (and MaterialFactory) goes away.
    static void clearShared();
};

} // namespace ya

#pragma once

#include "Core/Base.h"
#include "RHI/Core/ImageResource.h"
#include "RHI/Core/RenderTexture.h"
#include "Render3D/EnvironmentLighting/EnvironmentLightingProcessor.h"
#include "Render3D/Common/RenderViewportSnapshot.h"
#include "Render3D/Shadow/ShadowTypes.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace ya
{

struct Scene;
struct ShadowMapResources;

/// Debug/colour outputs one pipeline published this frame, for the inspector.
/// A panel-facing view of a pipeline's targets -- not renderer state and not an
/// execution input.
struct RenderPipelineDebugOutputCatalog
{
    bool                      bShadowMappingEnabled = false;
    /// The strategy's own shadow depth image and views, as owner handles. The
    /// catalog publishes resources; wrapping them into ImageResources per frame
    /// is allocation the panel pays for while nobody is looking.
    const ShadowMapResources* shadowMaps             = nullptr;
    std::shared_ptr<RenderTexture> viewOutputImageOwner      = nullptr;
    std::shared_ptr<RenderTexture> viewDepthImageOwner       = nullptr;
    std::shared_ptr<RenderTexture> postprocessOutputImageOwner   = nullptr;
    std::shared_ptr<RenderTexture> bloomExtractOwner             = nullptr;
    std::shared_ptr<RenderTexture> bloomBlurOwner                = nullptr;
    std::shared_ptr<RenderTexture> bloomCompositeOwner           = nullptr;
    std::shared_ptr<RenderTexture> ssaoOwner                     = nullptr;
    /// The SSR pass's reflection transient, present only on frames that asked
    /// for it: it is recycled with the graph in every other frame.
    std::shared_ptr<RenderTexture> ssrReflectionOwner            = nullptr;
    /// A forward View's opaque-pass normals, same rule: a graph transient that
    /// is only published on the frames an inspector asked for it.
    std::shared_ptr<RenderTexture> viewNormalsOwner              = nullptr;
    /// TAA's history weight and reprojection velocity, exported on the same
    /// terms as the other transients: only when an inspector asked.
    std::shared_ptr<RenderTexture> taaHistoryWeightOwner = nullptr;
    std::shared_ptr<RenderTexture> taaVelocityOwner      = nullptr;
    std::array<std::shared_ptr<RenderTexture>, 4> gBufferColorOwners{};
    bool                          bPostprocessingEnabled          = false;
};

/// Everything the debug catalog needs, already resolved to handles.
///
/// The catalog is a presentation of resources, so building it must not query
/// the renderer: the owner resolves the handles it is willing to expose and
/// hands them over. That keeps "which images does the inspector show" a pure
/// function of this value instead of a second traversal of renderer internals.
struct ViewportDebugCatalogInput
{
    bool bForwardPipeline  = false;
    bool bDeferredPipeline = false;

    RenderPipelineDebugOutputCatalog debugOutputs{};
    std::shared_ptr<RenderTexture>   brdfLut = nullptr;

    /// The inspect Scene's environment-lighting resolve state. Scene-bound on
    /// purpose: the entity-scoped lookups below are unambiguous only because
    /// this is one Scene's state, and the builder must not ask which Scene is
    /// current.
    const EnvironmentLightingProcessor::SceneWork* environmentLighting = nullptr;
    /// Scene to describe environment resources for, or null for none.
    Scene* inspectScene = nullptr;
};

/// Build the inspector's catalog: categories, slots and cube-face groups.
[[nodiscard]] YA_RENDER_3D_API RenderViewportDebugCatalog buildViewportDebugCatalog(
    const ViewportDebugCatalogInput& input);

/// Append only the image slots, reusing `catalog`'s slot metadata when it is
/// non-null (the cached-catalog path) and skipping it when it is not.
YA_RENDER_3D_API void appendViewportDebugImages(std::vector<RenderViewportDebugImageSlot>& images,
                                               RenderViewportDebugCatalog*                catalog,
                                               const ViewportDebugCatalogInput&           input);

/// Cheap digest of everything the catalog names. The owner compares it to the
/// digest it last built from, so an unchanged frame reuses the catalog instead
/// of rebuilding it.
[[nodiscard]] YA_RENDER_3D_API size_t viewportDebugCatalogSignature(
    const ViewportDebugCatalogInput& input);

/// Holds the catalog last built for one owner, keyed by its digest, so an
/// unchanged frame reuses it. Owned by whoever builds the snapshot the panel
/// reads -- the cache is part of this presentation concern, not of the renderer
/// that happens to hold the resources.
class ViewportDebugCatalogCache
{
  public:
    [[nodiscard]] std::shared_ptr<const RenderViewportDebugCatalog> get(
        const ViewportDebugCatalogInput& input);

  private:
    size_t                                            _signature = 0;
    std::shared_ptr<const RenderViewportDebugCatalog> _catalog;
};

} // namespace ya

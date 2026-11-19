#pragma once

#include "Core/Api.h"
#include "Render3D/Common/Shadow/Common/ShadowMapResources.h"
#include "Render3D/Deferred/DeferredFrameResourceSet.h"

#include <memory>

namespace ya
{

struct IRender;
struct ShadowSettings;
struct Extent2D;

/// Centralized resource manager for DeferredRenderPipeline.
/// Holds all Pipeline-lifetime persistent resources (frame resources, shadow maps).
/// Lifetime: Pipeline init → shutdown; resources rebuilt at safe points (frame boundaries).
struct YA_RENDER_3D_API DeferredResourceContext
{
    DeferredResourceContext() = default;
    ~DeferredResourceContext();

    /// Initialize all Pipeline-lifetime resources.
    /// Called once in DeferredRenderPipeline::init().
    void init(IRender* render);

    /// Release all held resources.
    /// Called in DeferredRenderPipeline::shutdown().
    void shutdown();

    /// Rebuild shadow maps at a safe point (frame boundary).
    /// Called when shadow settings change (resolution, format, cascade count).
    void rebuildShadowMaps(const ShadowSettings& settings);

    // ── Accessors ─────────────────────────────────────────────────────

    [[nodiscard]] ShadowMapResources& shadowMaps() { return _shadowMaps; }
    [[nodiscard]] const ShadowMapResources& shadowMaps() const { return _shadowMaps; }

    [[nodiscard]] DeferredFrameResourceSet* frameResources() { return _frameResources.get(); }
    [[nodiscard]] const DeferredFrameResourceSet* frameResources() const { return _frameResources.get(); }

private:
    IRender* _render = nullptr;

    /// Shadow depth maps for directional and point lights.
    /// Rebuilt when resolution/format changes (at safe point).
    ShadowMapResources _shadowMaps;

    /// Frame-level uniform buffers (camera, lights, SSAO params).
    /// Per-flight resources, initialized once, updated every frame.
    stdptr<DeferredFrameResourceSet> _frameResources;
};

} // namespace ya

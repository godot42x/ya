#pragma once

#include "Render3D/Common/AntiAliasingMode.h"
#include "Render3D/Common/PostProcessingState.h"
#include "Render3D/Common/ShadowSettings.h"
#include "Render3D/Common/FogSettings.h"
#include "RHI/RenderDefines.h"

#include <cstdint>

namespace ya
{

/// Which render strategy a pipeline is. It is the pipeline's identity, so a
/// caller can ask what it is dealing with without downcasting into a concrete
/// `ForwardRenderPipeline` / `DeferredRenderPipeline` to find out.
enum class ERenderPipelineKind : uint8_t
{
    Forward,
    Deferred,
};

[[nodiscard]] inline const char* toString(ERenderPipelineKind kind)
{
    return kind == ERenderPipelineKind::Forward ? "Forward" : "Deferred";
}

/// The pipeline a backend's tier can start on when the host names none. A compatible backend -- no
/// SSBO, no compute, no push-constant stage -- can only run the forward path, and deciding it here
/// keeps the rule next to the identity it produces: one place, testable without a device.
[[nodiscard]] inline ERenderPipelineKind defaultRenderPipelineFor(ERenderAPI::T api)
{
    return api == ERenderAPI::OpenGL ? ERenderPipelineKind::Forward : ERenderPipelineKind::Deferred;
}

/// The settings surface of a render strategy, as one value.
///
/// The two blocks are not symmetrical and the type says which is which: `shadow`
/// and `postProcessing` are read by both strategies, while the strategy-specific
/// switches below are read by the deferred one. A forward pipeline carries the
/// block it was handed and reads none of it -- which `kind` states, so the editor
/// gates its deferred-only controls on `kind` instead of asking which concrete
/// pipeline object is active.
///
/// This replaced `DeferredRenderPipeline::SettingsSnapshot` plus Forward's own
/// post/shadow accessors. The editor used to reach those through a `dynamic_cast`
/// to the concrete pipeline, which made "what settings exist" a question about
/// the class hierarchy rather than about the renderer.
struct RenderPipelineSettings
{
    ERenderPipelineKind kind = ERenderPipelineKind::Deferred;

    ShadowSettings      shadow{};
    PostProcessingState postProcessing{};
    /// Distance fog (see FogSettings). Off by default: an effect that is on by
    /// default moves every baseline, and fog touches every distant pixel.
    ///
    /// This struct is the single source of truth: the pipeline copies it into
    /// the stage that runs it, and reads it back for `currentSettings()`, so an
    /// editor never sees a value the pass disagreed with.
    ///
    /// Forward does not read this yet: it has no BeforeBloom point wired, so a
    /// Forward pipeline runs fog-free until that alignment lands (plan F-03).
    FogSettings         fog{};

    // ── Read by the deferred strategy ─────────────────────────────────
    /// The editor's world grid is a debug overlay, not scene content: it draws on
    /// top of the colour stream and is the one thing in the image that is not the
    /// renderer's own output. Off leaves the depth/colour passes untouched, so it
    /// is safe to compare frames with and without it.
    bool  bShowWorldGrid    = true;
    bool  bSSAOEnabled      = true;
    bool  bSSAOBlurEnabled  = false;
    float ssaoRadius        = 0.6f;
    float ssaoBias          = 0.025f;
    float ssaoPower         = 1.5f;
    float ssaoIntensity     = 2.5f;
    /// Screen-space reflection at the AfterLighting point. Off by default: the
    /// effect changes the View colour, so shipping it enabled would change
    /// every existing image.
    bool  bSSREnabled          = false;
    float ssrMaxDistance       = 8.0f;
    float ssrThickness         = 0.25f;
    float ssrIntensity         = 1.0f;
    float ssrFadeEdge          = 0.1f;
    float ssrStepCount         = 24.0f;
    float ssrMinStartOffset    = 0.01f;
    bool  ssrAllowOffscreenRays = false;
    bool  bPBRDiffuseIBL       = true;
    bool  bPBRSpecularIBL   = true;
    /// The one anti-aliasing mode this pipeline runs (see `EAntiAliasing`): Off,
    /// FXAA or TAA. Off is the engine's pixel baseline, so every existing baseline
    /// keeps its image. FXAA and TAA are mutually exclusive by construction --
    /// they used to be two independent switches that could both be on.
    EAntiAliasing antiAliasing = EAntiAliasing::Off;
    /// Weight the resolved history keeps. 0.9 = 10% of the current frame, which
    /// is one second's worth of samples at 60 Hz; lower converges faster and
    /// flickers more.
    float taaHistoryBlend      = 0.9f;
    /// Variance-clipping width in standard deviations of the current pixel's 3x3
    /// neighbourhood. Wider keeps more history (smoother, more ghosting), zero
    /// disables the clip and leaves only the min/max clamp.
    float taaVarianceClipGamma = 1.25f;
};

} // namespace ya

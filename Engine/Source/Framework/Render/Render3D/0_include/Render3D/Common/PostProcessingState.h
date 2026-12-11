#pragma once

#include "Core/Api.h"
#include "Core/Reflection/Reflection.h"

#include <cstdint>

namespace ya
{

/// The look projection of `PostProcessingState`: every field a look edit may
/// change, and nothing else. The defaults are the engine's neutral look, which
/// is also where a script's options table starts, so an empty value means
/// "tone-map plus gamma, no grade".
///
/// `grayscale` / `kernel` carry their enum as a number because the numbers
/// arrive from scripts; `applyLook` is the one place they become enums.
struct PostProcessingLookOptions
{
    bool    bToneMap       = true;
    bool    bGamma         = true;
    float   exposure       = 0.6f;
    bool    bBloom         = false;
    float   bloomThreshold = 1.0f;
    float   bloomStrength  = 0.8f;
    int64_t grayscale      = 0; ///< 0 none, 1 average, 2 weighted
    int64_t kernel         = 0; ///< 0 none, 1 sharpen, 2 blur, 3 edge
    bool    bGrain         = false;
    bool    bInversion     = false;

    YA_REFLECT_BEGIN_NAMED(PostProcessingLookOptions, "PostProcessingLookOptions")
    YA_REFLECT_FIELD(bToneMap)
    YA_REFLECT_FIELD(bGamma)
    YA_REFLECT_FIELD(exposure)
    YA_REFLECT_FIELD(bBloom)
    YA_REFLECT_FIELD(bloomThreshold)
    YA_REFLECT_FIELD(bloomStrength)
    YA_REFLECT_FIELD(grayscale)
    YA_REFLECT_FIELD(kernel)
    YA_REFLECT_FIELD(bGrain)
    YA_REFLECT_FIELD(bInversion)
    YA_REFLECT_END()
    YA_REFLECT_VALUE_STRUCT()
};

struct PostProcessingState
{
    enum class EGrayscaleMode : uint32_t
    {
        None = 0,
        Average,
        Weighted,
    };

    enum class EKernelMode : uint32_t
    {
        None = 0,
        Sharpen,
        Blur,
        EdgeDetection,
    };

    enum class EToneMappingCurve : uint32_t
    {
        ACES = 0,
        Uncharted2,
    };

    bool              bEnableInversion       = false;
    EGrayscaleMode    grayscaleMode          = EGrayscaleMode::None;
    EKernelMode       kernelMode             = EKernelMode::None;
    bool              bEnableToneMapping     = true;
    EToneMappingCurve toneMappingCurve       = EToneMappingCurve::ACES;
    float             exposure               = 0.6f;
    bool              bEnableGammaCorrection = true;
    float             gamma                  = 2.2f;
    bool              bEnableRandomGrain     = false;
    float             randomGrainStrength    = 0.05f;
    float             kernelTexelOffset      = 1.0f / 300.0f;

    bool              bEnableBloom           = false;
    float             bloomThreshold         = 1.0f;
    float             bloomSoftKnee          = 0.25f;
    float             bloomExtractIntensity  = 1.0f;
    uint32_t          bloomBlurPasses        = 5;
    float             bloomStrength          = 0.8f;

    /// FXAA tuning. Whether FXAA *runs* is not here: that is
    /// `RenderPipelineSettings::antiAliasing`, so the switch cannot disagree with
    /// the mode. These two only shape the effect when the mode is FXAA.
    /// Cap on the subpixel (non-edge) softening term; 0 is edge blend only.
    float             fxaaSubpixelQuality    = 0.75f;
    /// Relative luma range a pixel must exceed to count as an edge. Higher
    /// leaves more text and thin geometry alone at the cost of some edges.
    float             fxaaEdgeThreshold      = 0.125f;

    /// Write every look field from `look`. This is the projection a look edit
    /// goes through -- scripted (`render.setLook`) or authored in the editor --
    /// so the field mapping and the enum clamps exist once. Fields outside the
    /// look (tone curve, gamma, grain strength, kernel texel offset, bloom knee
    /// / passes / extract) keep their value: the look options carry none of them.
    YA_RENDER_3D_API void applyLook(const PostProcessingLookOptions& look);

    /// The current look as options, the read side of `applyLook`. A caller that
    /// changes one look field takes the rest through the same projection instead
    /// of reassigning them by hand.
    [[nodiscard]] YA_RENDER_3D_API PostProcessingLookOptions lookOptions() const;

    /// Display compose for an input that is ALREADY display-encoded (a View's
    /// display image). Every stage here is a look-changing stage, and this image
    /// has already been through them, so any flag left on grades it twice: an
    /// ACES curve plus a second gamma is exactly what a windowed present used to
    /// apply on top of the View's own finalize.
    [[nodiscard]] static PostProcessingState passThrough()
    {
        PostProcessingState state;
        state.bEnableToneMapping     = false;
        state.bEnableGammaCorrection = false;
        return state;
    }

    /// Grading off, display encoding kept. A View's color attachment is linear
    /// HDR, so the image still has to be encoded before anything can present
    /// it: switching postprocessing off removes how the image *looks*, it does
    /// not remove the pass that makes it a display image. Gamma is the encoding
    /// and stays as configured; everything that shapes the look goes neutral.
    [[nodiscard]] PostProcessingState withoutGrading() const
    {
        PostProcessingState state = *this;
        state.bEnableInversion    = false;
        state.grayscaleMode       = EGrayscaleMode::None;
        state.kernelMode          = EKernelMode::None;
        state.bEnableToneMapping  = false;
        state.bEnableRandomGrain  = false;
        state.bEnableBloom        = false;
        // Antialiasing is not touched: it is not a grade (it lives on the
        // pipeline settings as a mode). Being display quality like the gamma
        // that survives here, turning grading off must not decide it.
        return state;
    }
};

} // namespace ya

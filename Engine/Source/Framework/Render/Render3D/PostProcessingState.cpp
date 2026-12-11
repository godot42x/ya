#include "Render3D/Common/PostProcessingState.h"

#include <algorithm>

namespace ya
{

void PostProcessingState::applyLook(const PostProcessingLookOptions& look)
{
    bEnableToneMapping     = look.bToneMap;
    bEnableGammaCorrection = look.bGamma;
    exposure               = look.exposure;
    bEnableBloom           = look.bBloom;
    bloomThreshold         = look.bloomThreshold;
    bloomStrength          = look.bloomStrength;
    // A script hands plain numbers; the enums stop at their last member, so a
    // stale value can never index past what the shader branches on.
    grayscaleMode      = static_cast<EGrayscaleMode>(std::clamp<int64_t>(look.grayscale, 0, 2));
    kernelMode         = static_cast<EKernelMode>(std::clamp<int64_t>(look.kernel, 0, 3));
    bEnableRandomGrain = look.bGrain;
    bEnableInversion   = look.bInversion;
}

PostProcessingLookOptions PostProcessingState::lookOptions() const
{
    PostProcessingLookOptions look;
    look.bToneMap       = bEnableToneMapping;
    look.bGamma         = bEnableGammaCorrection;
    look.exposure       = exposure;
    look.bBloom         = bEnableBloom;
    look.bloomThreshold = bloomThreshold;
    look.bloomStrength  = bloomStrength;
    look.grayscale      = static_cast<int64_t>(grayscaleMode);
    look.kernel         = static_cast<int64_t>(kernelMode);
    look.bGrain         = bEnableRandomGrain;
    look.bInversion     = bEnableInversion;
    return look;
}

} // namespace ya

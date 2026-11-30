#pragma once

#include "Common/Helper.slang"

// The tree's one screen-space convention, defined here and nowhere else.
//
// The colour stream is rasterised with a negative-height viewport
// (DeferredRenderPipeline::_bReverseViewportY, refused otherwise), so storage
// row 0 is the top row of the screen. A fullscreen pass writes with an
// unflipped viewport, which makes its own clip-derived uv address exactly the
// texel it covers -- that is why sampling here is plain and needs no flip.
//
// Reading a GBuffer/depth that the 3D passes wrote goes the other way: those
// targets are stored with the flip, so a pass converting storage uv back to
// clip space crosses that one axis. That single conversion lives here; a pass
// that wrote its own copy would be re-deriving a fact about the tree.

/// Clip position of a fullscreen triangle vertex -> the uv this pass samples.
inline float2 screenUVFromClipPos(float2 clipXY)
{
    float2 uv = clipXY * 0.5 + 0.5;
#if defined(YA_GL)
    // The GL translator flips gl_Position.y; the vertex position this uv came from did not
    // move, so the sample has to cross the same axis to land on the texel it covers.
    uv.y = 1.0 - uv.y;
#endif
    return uv;
}

/// Storage uv of a flipped target -> clip position, for the projection matrices.
inline float2 clipPosFromStorageUV(float2 uv)
{
    return float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
}

/// World/view position -> storage uv, for projecting a sample into a target.
inline float2 storageUVFromClipPos(float2 clipXY)
{
    float2 uv = clipXY * 0.5 + 0.5;
    return float2(uv.x, 1.0 - uv.y);
}

/// Depth-buffer uv + depth -> view-space position, through this frame's matrix.
inline float3 viewPositionFromStorageUV(float2 uv, float depth, float4x4 invProjectMat)
{
    float4 clip = float4(clipPosFromStorageUV(uv), depth, 1.0);
    float4 view = mul(invProjectMat, clip);
    return view.xyz / max(view.w, 1e-6);
}

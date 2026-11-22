#pragma once

// One entry in the frame's light-instance list. The scene's authored lights
// (PointLightComponent and its SpotLightComponent sibling) become instances
// here each frame; the deferred path uploads them as a storage buffer, the
// forward path through its per-frame ring.
//
// This is the only definition of that entry: deferred, PBR forward and Phong
// forward all include this file, so the three buffers agree on the field set
// by construction instead of by three edits kept in sync.
enum LightInstanceKind : uint
{
    Omni = 0,
    Spot = 1,
};

// The shadow map this light reads, carried by the light itself: its own view
// projection, that map's texel size and depth slack, and the slice it owns.
// One record per light means the shading term never re-derives which slice a
// light owns, and a new projected light type adds no side table.
struct LightShadow
{
    float4x4 viewProjection;
    float    texelSize;
    float    bias;
    // uSpotShadowMap slice for a spot, cube index in the cube array for an
    // omni; -1 when this View gave the light no shadow map.
    int      mapIndex;
};

// One light instance: omni or spot. Both shade through the same loop; spots
// apply the cone factor on top.
struct LightInstance
{
    float3 position;
    float3 color;
    float  intensity;
    // How far the light reaches: the depth range of its cube map, never a
    // statement about whether it has one (that is shadow.mapIndex).
    float  range;

    float3 spotDir;
    float  innerCos;
    float  outerCos;
    uint   kind;

    LightShadow shadow;
};

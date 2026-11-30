#pragma once

#include "Common/Helper.slang"

#ifndef ENABLE_SKINNING
    #define ENABLE_SKINNING 0
#endif

#ifndef SKINNING_SET_INDEX
    #define SKINNING_SET_INDEX 3
#endif

// 1 means the palette arrives as texels instead of a storage buffer. GL 4.1 has no SSBO, so the GL
// backend appends this when its device answers no storage buffer; Vulkan leaves it unset. It is a
// bake axis, not a runtime switch: it changes what the module's binding is, so the module has to be
// built for the backend that will use it.
#ifndef YA_SKINNING_TEXTURE
    #define YA_SKINNING_TEXTURE 0
#endif

#if ENABLE_SKINNING
    #define YA_SKINNING_VERTEX_FIELDS \
        [[vk::location(4)]] vector<int32_t, MAX_BONE_WEIGHT_PER_VERTEX> boneIDs : BONE_IDS; \
        [[vk::location(5)]] vector<float, MAX_BONE_WEIGHT_PER_VERTEX> weights : WEIGHTS;
#else
    #define YA_SKINNING_VERTEX_FIELDS
#endif

struct SkinningPalette
{
    mat4 boneMatrices[MAX_BONE_COUNT];
};

#if ENABLE_SKINNING
    #if YA_SKINNING_TEXTURE
[[vk::binding(0, SKINNING_SET_INDEX)]] Texture2D<float4> uSkinningTexels;
    #else
[[vk::binding(0, SKINNING_SET_INDEX)]] StructuredBuffer<SkinningPalette> uSkinningPalettes;
    #endif

inline mat4 loadSkinningBoneMatrix(int paletteIndex, int boneID)
{
    #if YA_SKINNING_TEXTURE
    // One matrix is four texels, packed column by column: x = boneID * 4 + column, y = palette
    // index. Both indices are constants of the palette format, so no GetDimensions is needed --
    // the texture's width is fixed by the packing, not asked of the driver.
    const int    x  = boneID * 4;
    const float4 c0 = uSkinningTexels.Load(int3(x + 0, paletteIndex, 0));
    const float4 c1 = uSkinningTexels.Load(int3(x + 1, paletteIndex, 0));
    const float4 c2 = uSkinningTexels.Load(int3(x + 2, paletteIndex, 0));
    const float4 c3 = uSkinningTexels.Load(int3(x + 3, paletteIndex, 0));
    // The texels are the matrix's columns in memory order; the constructor fills rows.
    return transpose(mat4(c0, c1, c2, c3));
    #else
    return uSkinningPalettes[paletteIndex].boneMatrices[boneID];
    #endif
}
#endif

struct SkinningResult
{
    float4 localPos;
    float3 localNormal;
    float3 localTangent;
};

inline SkinningResult makeDefaultSkinningResult(float3 pos, float3 normal, float3 tangent)
{
    SkinningResult result;
    result.localPos     = float4(pos, 1.0);
    result.localNormal  = normal;
    result.localTangent = tangent;
    return result;
}

inline SkinningResult applySkinning(float3 pos,
                                    float3 normal,
                                    float3 tangent,
                                    int paletteIndex,
                                    vector<int32_t, MAX_BONE_WEIGHT_PER_VERTEX> boneIDs,
                                    vector<float, MAX_BONE_WEIGHT_PER_VERTEX> weights)
{
    SkinningResult result = makeDefaultSkinningResult(pos, normal, tangent);

#if ENABLE_SKINNING
    if (paletteIndex < 0) {
        return result;
    }

    mat4 blendedSkinMat = mat4(0.0);
    mat3 blendedNormalSkinMat = mat3(0.0);
    bool hasWeights = false;

    for (int i = 0; i < MAX_BONE_WEIGHT_PER_VERTEX; ++i) {
        int boneID = boneIDs[i];
        float weight = weights[i];
        if (boneID < 0 || weight <= 0.001) {
            continue;
        }

        mat4 boneMat = loadSkinningBoneMatrix(paletteIndex, boneID);
        mat3 boneMat3 = float3x3(boneMat[0].xyz, boneMat[1].xyz, boneMat[2].xyz);

        blendedSkinMat += boneMat * weight;
        blendedNormalSkinMat += transpose(inverse3x3(boneMat3)) * weight;
        hasWeights = true;
    }

    if (hasWeights) {
        result.localPos = mul(blendedSkinMat, result.localPos);
        result.localNormal = normalize(mul(blendedNormalSkinMat, result.localNormal));
        result.localTangent = normalize(mul(blendedNormalSkinMat, result.localTangent));
    }
#endif

    return result;
}

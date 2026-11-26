// PhongLit.slang
// Slang translation of Engine/Shader/GLSL/PhongLit/PhongLit.glsl
// Contains vertex and fragment stages for Phong / Blinn-Phong lighting.

// ============================================================
// Shared type definitions (previously in Types.slang)
// These structs must match the C++ side layout (std140).
// A C++ header is auto-generated from this file by slang_gen_header.py.
// ============================================================

#include "Common/Limits.slang"
#include "Common/LightInstance.slang"
#include "Common/Helper.slang"
#include "Common/Skinning.slang"
#include "Common/ShadowPcf.slang"
#include "Common/DirectionalShadow.slang"
#include "Common/SpotShadowSampling.slang"
#include "Common/PointShadow.slang"
#include "DeferredRender/PhongParams.slang"

// Shadow permutations. The host always emits both macros with an explicit value;
// the defaults here only keep a hand-compiled shader honest, and they match the
// "shadow maps are off" meaning the other lit shaders use.
#ifndef YA_DEFERRED_ENABLE_SHADOW_MAPPING
    #define YA_DEFERRED_ENABLE_SHADOW_MAPPING 0
#endif
#ifndef YA_DEFERRED_ENABLE_POINT_LIGHT_SHADOW
    #define YA_DEFERRED_ENABLE_POINT_LIGHT_SHADOW 0
#endif


// The tier seam for point/spot shadows (see LightPass.slang): the compatible
// build replaces this function with per-face sampling and a constant index.
float sampleShadowCubeArray(vec3 sampleDir, uint lightIndex)
{
    return uLightInstanceCubeArray.Sample(float4(sampleDir, float(lightIndex))).x;
}

struct DirectionalLight
{
    float3 direction;
    float3 color;
    float  intensity;
    float4x4 shadowMatrices[MAX_DIRECTIONAL_CASCADES];
    float4 cascadeSplits;
    float4 cascadeTexelWorld;
    float4 cascadeDepthRange;
    uint cascadeCount;
    uint  shadowFilter;
    float shadowTexelSize;
    float biasTexels;
    float normalBiasTexels;
};

// One light instance: omni or spot. The legacy attenuation
struct FrameData
{
    float4x4 projMat;
    float4x4 viewMat;
    int2     resolution;
    uint     frameIdx;
    float    time;
    float3   cameraPos;
};

struct LightData
{
    DirectionalLight dirLight;
    LightInstance    lightInstances[MAX_POINT_LIGHTS];
    uint             numLightInstances;
    uint             hasDirectionalLight;
};

struct DebugData
{
    uint   bDebugNormal;
    uint   bDebugDepth;
    uint   bDebugUV;
    float4 floatParam;
};

// ============================================================
// Shared bindings (mirroring GLSL layout)
// ============================================================

// set=0 : Frame-level uniforms
[[vk::binding(0, 0)]] ConstantBuffer<FrameData,Std140DataLayout>  uFrame;
[[vk::binding(1, 0)]] ConstantBuffer<LightData,Std140DataLayout>  uLit;
[[vk::binding(2, 0)]] ConstantBuffer<DebugData,Std140DataLayout>  uDebug;

// set=1 : Material textures (combined image samplers, matching GLSL sampler2D)
[[vk::binding(0, 1)]]  Sampler2D    uTexDiffuse;
[[vk::binding(1, 1)]]  Sampler2D    uTexSpecular;
[[vk::binding(2, 1)]]  Sampler2D    uTexReflection;
[[vk::binding(3, 1)]]  Sampler2D    uTexNormal;

// set=2 : Material parameters. The declaration lives in
// DeferredRender/PhongParams.slang so both passes bind one layout.
[[vk::binding(0, 2)]] ConstantBuffer<PhongParamsData> uParams;

// set=3 : Environment map (combined image sampler)
[[vk::binding(0, 3)]]  TextureCube  uSkyBox;
[[vk::binding(0, 3)]]  SamplerState sSkyBox;

// set=4 : Shadow maps (combined image sampler)
[[vk::binding(0, 4)]]  Sampler2DArray uDirectionalLightShadowMap;
[[vk::binding(1, 4)]]  SamplerCubeArray uLightInstanceCubeArray;
[[vk::binding(2, 4)]]  Sampler2DArray   uSpotShadowMap;

// Push constants
struct PushConstants
{
    float4x4 modelMat;
    int      skinningPaletteIndex;
};

[[vk::push_constant]] PushConstants pc;

// ============================================================
// Math helpers (Slang does not provide a built-in matrix inverse)
// ============================================================

// ============================================================
// Vertex / Fragment inter-stage IO
// ============================================================
struct VSOutput
{
    float4 sv_position          : SV_Position;
    float3 worldPos            : WorldPos;
    float2 texcoord            : TEXCOORD;
    float3 normal              : Normal;
    float4 fragLightSpacePos   : LightSpacePos;
};

// ============================================================
// MARK: Vertex Shader
// ============================================================
struct VSInput
{
    [[vk::location(0)]] float3 aPos      : POSITION;
    [[vk::location(1)]] float2 aTexcoord : TEXCOORD;
    [[vk::location(2)]] float3 aNormal   : NORMAL;
    [[vk::location(3)]] float3 aTangent  : TANGENT;
    YA_SKINNING_VERTEX_FIELDS
};

[shader("vertex")]
VSOutput vertMain(VSInput input) 
{
    float4 localPos = float4(input.aPos, 1.0);
    float3 localNormal = input.aNormal;
    float3 localTangent = input.aTangent;

#if ENABLE_SKINNING
    SkinningResult skinned = applySkinning(input.aPos, input.aNormal, input.aTangent, uint(pc.skinningPaletteIndex), input.boneIDs, input.weights);
    localPos = skinned.localPos;
    localNormal = skinned.localNormal;
    localTangent = skinned.localTangent;
#endif

    float4 pos = mul(pc.modelMat, localPos);

    VSOutput output;
    output.worldPos  = pos.xyz;
    output.texcoord  = input.aTexcoord;
    output.fragLightSpacePos = float4(0.0, 0.0, 0.0, 0.0);

    output.sv_position = mul(uFrame.projMat, mul(uFrame.viewMat, pos));

    // Normal matrix = transpose(inverse(mat3(modelMat)))
    float3x3 modelMat3 = float3x3(
        pc.modelMat[0].xyz,
        pc.modelMat[1].xyz,
        pc.modelMat[2].xyz
    );
    float3x3 normalMatrix = transpose(inverse3x3(modelMat3));
    output.normal = mul(normalMatrix, localNormal);

    // Directional light space transform
    if (uLit.hasDirectionalLight == 1)
    {
        output.fragLightSpacePos = mul(uLit.dirLight.shadowMatrices[0], pos);
    }

    return output;
}

// ============================================================
// MARK: Fragment Shader helpers
// ============================================================

float calculateSpec(float3 norm, float3 lightDir, float3 viewDir, float shininess)
{
    // Blinn-Phong halfway vector
    float3 halfwayDir = normalize(lightDir + viewDir);
    float spec = pow(max(dot(norm, halfwayDir), 0.0), shininess);
    return spec;
}

float sampleDirectionalCascade(vec3 worldPos, vec3 norm, vec3 lightDir, uint cascadeIndex)
{
    // The offset is sized by the cascade texel, so it cannot be applied before the
    // cascade is known.
    vec3 biasedWorldPos = directionalNormalOffsetWorld(
        worldPos, norm, uLit.dirLight.normalBiasTexels, uLit.dirLight.cascadeTexelWorld[cascadeIndex]);
    float4 fragLightSpacePos = mul(uLit.dirLight.shadowMatrices[cascadeIndex], float4(biasedWorldPos, 1.0));
    float w = fragLightSpacePos.w;
    if (abs(w) < 1e-6) {
        return 0.0;
    }

    float3 projCoords = fragLightSpacePos.xyz / w;
    float2 uv = projCoords.xy * 0.5 + 0.5;
    float curDepth = projCoords.z;

    // Tolerate both ZO [0,1] and NO [-1,1] depth conventions.
    if (curDepth < 0.0 || curDepth > 1.0) {
        float curDepth01 = curDepth * 0.5 + 0.5;
        if (curDepth01 >= 0.0 && curDepth01 <= 1.0) {
            curDepth = curDepth01;
        }
    }

    // Outside the cascade there is no shadow information, and a fragment the
    // cascade does not cover is not occluded: return 0 (= lit), not 1.
    if (curDepth <= 0.0 || curDepth >= 1.0 || uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
        return 0.0;
    }

    float bias = directionalSlackDepth(norm, lightDir, uLit.dirLight.biasTexels,
                                    uLit.dirLight.cascadeTexelWorld[cascadeIndex],
                                    uLit.dirLight.cascadeDepthRange[cascadeIndex]);
    return shadowPcf(uDirectionalLightShadowMap, uv, cascadeIndex, curDepth, bias,
                     uLit.dirLight.shadowTexelSize, uLit.dirLight.shadowFilter);
}

float calculateDirectionalShadow(vec3 worldPos, vec3 norm, vec3 lightDir)
{
#if !YA_DEFERRED_ENABLE_SHADOW_MAPPING
    // Returns the shadow factor (1 = occluded); callers multiply by (1 - shadow),
    // so the fallback is 0.
    return 0.0;
#else
    if (uLit.dirLight.cascadeCount == 0) {
        // The light casts nothing: the switch is off, so there is no map to read.
        return 0.0;
    }
    float viewDepth = max(-mul(uFrame.viewMat, float4(worldPos, 1.0)).z, 0.0);
    CascadeSample cascade = selectDirectionalCascadeBlend(viewDepth, uLit.dirLight.cascadeSplits, uLit.dirLight.cascadeCount);

    float shadow = sampleDirectionalCascade(worldPos, norm, lightDir, cascade.primary);
    if (cascade.blend > 0.0) {
        float coarse = sampleDirectionalCascade(worldPos, norm, lightDir, cascade.secondary);
        shadow = lerp(shadow, coarse, cascade.blend);
    }
    return shadow;
#endif
}


float3 calculateDirLight(
    DirectionalLight dirLight,
    float3 norm, float3 viewDir,
    float3 diffuseTexColor, float3 specularTexColor)
{
    const float ambientFactor = 0.03;
    float3 lightDir = normalize(-dirLight.direction);
    float diff = max(dot(norm, lightDir), 0.0);
    float spec = calculateSpec(norm, lightDir, viewDir, uParams.shininess);
    float3 radiance = dirLight.color * dirLight.intensity;

    float3 ambient  = ambientFactor * radiance * diffuseTexColor  * uParams.ambient;
    float3 diffuse  = radiance * diff  * diffuseTexColor  * uParams.diffuse;
    float3 specular = radiance * spec  * specularTexColor * uParams.specular;

    // Shadow
    // Reuse the interpolated fragLightSpacePos from the fragment input
    // (passed via the global fInput variable set in fragMain)
    float shadow = _fragLightSpacePos_shadow;
    return ambient + (1.0 - shadow) * (diffuse + specular);
}

float3 calculateLightInstance(
    in LightInstance lightInstance,
    float3 fragPos, float3 norm, float3 viewDir,
    float3 diffuseTexColor, float3 specularTexColor,
    int instanceIndex)
{
    const float ambientFactor = 0.03;
    float3 lightDir = normalize(lightInstance.position - fragPos);

    float diff = max(dot(norm, lightDir), 0.0);
    float spec = calculateSpec(norm, lightDir, viewDir, uParams.shininess);

    float3 radiance = lightInstance.color * lightInstance.intensity;
    float3 ambient  = ambientFactor * radiance * diffuseTexColor  * uParams.ambient;
    float3 diffuse  = radiance * diff  * diffuseTexColor  * uParams.diffuse;
    float3 specular = radiance * spec  * specularTexColor * uParams.specular;

    // Spot light
    if (lightInstance.kind == uint(LightInstanceKind::Spot))
    {
        float theta   = dot(lightDir, normalize(-lightInstance.spotDir));
        float epsilon = lightInstance.innerCos - lightInstance.outerCos;
        float intensity = clamp((theta - lightInstance.outerCos) / epsilon, 0.0, 1.0);
        ambient  *= intensity;
        diffuse  *= intensity;
        specular *= intensity;
    }

    // Shadow: only sample the cube array when the host compiled this pass with
    // shadow mapping and point-light shadows enabled. The atlas image exists in
    // every permutation, but without those passes it is never rendered, so a
    // sample here would invent occluders out of uninitialized depth.
    float3 sampleDir   = fragPos - lightInstance.position;
    float  currentDepth = length(sampleDir);
    float  shadow      = 0.0;
#if YA_DEFERRED_ENABLE_SHADOW_MAPPING && YA_DEFERRED_ENABLE_POINT_LIGHT_SHADOW
    if (lightInstance.shadow.mapIndex < 0) {
        shadow = 0.0;
    }
    else if (lightInstance.kind == uint(LightInstanceKind::Spot)) {
        float4 lightSpace = mul(lightInstance.shadow.viewProjection, float4(fragPos, 1.0));
        shadow = spotShadowTerm(uSpotShadowMap, lightSpace, uint(lightInstance.shadow.mapIndex), lightInstance.shadow.bias,
                                lightInstance.shadow.texelSize, uLit.dirLight.shadowFilter);
    }
    else {
        float closestDepth = sampleShadowCubeArray(sampleDir, uint(lightInstance.shadow.mapIndex));
        closestDepth *= lightInstance.range;
        float bias = pointShadowSlackWorld(currentDepth, lightInstance.shadow.texelSize);
        shadow = (currentDepth - bias > closestDepth)? 1.0: 0.0;
    }
#endif

    // Attenuation: inverse square, the same falloff the deferred Phong path
    // and both PBR paths use. The legacy constant/linear/quadratic terms with
    // the authored defaults are about 3x brighter at two metres and diverge
    // further out, which is why forward Phong looked brighter than deferred.
    float attenuation = 1.0 / max(currentDepth * currentDepth, 0.0001);

    return (ambient + (1-shadow) * (diffuse + specular)) * attenuation;
}

// ============================================================
// MARK: Fragment Shader
// ============================================================

// Module-level variable for shadow calculation (set in fragMain, read in calculateDirLight)
static float _fragLightSpacePos_shadow = 0.0;

struct FragmentOutput
{
    float4 color : SV_Target;
    /// Second color target: world normal. The forward strategy writes it so a
    /// screen-space effect reads a real normal instead of guessing one from the
    /// depth gradient.
    float4 normal : SV_Target1;
};

[shader("fragment")]
FragmentOutput fragMain(VSOutput input, bool isFrontFace : SV_IsFrontFace)
{
    FragmentOutput OUT;
    float3 norm    = normalize(input.normal);
    if (!isFrontFace) {
        norm = -norm;
    }
    float3 viewDir = normalize(uFrame.cameraPos - input.worldPos);
    OUT.normal     = float4(norm, 1.0);

    // Debug: normals
    if (uDebug.bDebugNormal != 0)
    {
        OUT.color = float4(norm * 0.5 + 0.5, 1.0);
        return OUT;
    }

    // Debug: depth
    if (uDebug.bDebugDepth != 0)
    {
        const float near = 0.1;
        const float far  = 100.0;
        float d = input.fragLightSpacePos.z; // approximate; use SV_Position.z in practice
        d = d * 2.0 - 1.0;
        d = (2.0 * near * far) / ((far + near) - d * (far - near));
        d = (d - near) / (far - near);
        OUT.color = float4(d, d, d, 1.0);
        return OUT;
    }

    // UV transforms
    float2 uv0 = mul(uParams.textures[ETextureSlot::Diffuse].uvTransform, float3(input.texcoord, 1.0)).xy;
    float2 uv1 = mul(uParams.textures[ETextureSlot::Specular].uvTransform, float3(input.texcoord, 1.0)).xy;
    float2 uv2 = mul(uParams.textures[ETextureSlot::Reflection].uvTransform, float3(input.texcoord, 1.0)).xy;

    // Debug: UV
    if (uDebug.bDebugUV != 0)
    {
        OUT.color = float4(uv0.x, uv0.y, 0.0, 1.0);
        return OUT;
    }

    // Sample textures
    float4 diffuseTexColor  = float4(1.0, 1.0, 1.0, 1.0);
    float4 specularTexColor = float4(1.0, 1.0, 1.0, 1.0);

    if (uParams.textures[ETextureSlot::Diffuse].bEnable != 0)
        diffuseTexColor = uTexDiffuse.Sample( uv0);

    if (uParams.textures[ETextureSlot::Specular].bEnable != 0)
        specularTexColor = uTexSpecular.Sample(uv1);

    if (uParams.alphaMode == EAlphaMode::MASK && diffuseTexColor.a * uParams.opacity < uParams.alphaCutoff)
    {
        discard;
    }

    // Accumulate lighting
    float3 lighting = float3(0.0, 0.0, 0.0);

    // Pre-calculate directional shadow for the helper function
    if (uLit.hasDirectionalLight == 1)
    {
        float3 dirLightDir = normalize(-uLit.dirLight.direction);
#if YA_DEFERRED_ENABLE_SHADOW_MAPPING
        _fragLightSpacePos_shadow = calculateDirectionalShadow(
            input.worldPos, norm, dirLightDir);
#endif

        lighting += calculateDirLight(
            uLit.dirLight, norm, viewDir,
            diffuseTexColor.xyz, specularTexColor.xyz);
    }

    for (uint i = 0; i < uLit.numLightInstances && i < MAX_POINT_LIGHTS; ++i)
    {
        lighting += calculateLightInstance(
            uLit.lightInstances[i], input.worldPos, norm, viewDir,
            diffuseTexColor.xyz, specularTexColor.xyz, i);
    }

    // Reflection (environment map)
    if (uParams.textures[ETextureSlot::Reflection].bEnable != 0)
    {
        float3 I = normalize(-viewDir);
        float3 R = reflect(I, norm);
        float4 reflectionColor = uSkyBox.Sample(sSkyBox, R);
        float4 reflectionRatio = uTexReflection.Sample(uv2);
        lighting += (reflectionColor * reflectionRatio).xyz;
    }

    float outAlpha = (uParams.alphaMode == EAlphaMode::BLEND) ? diffuseTexColor.a * uParams.opacity : 1.0;
    OUT.color = float4(lighting, outAlpha);
    return OUT;
}

#include "Common/Limits.slang"
#include "Common/LightInstance.slang"
#include "Common/ShadowPcf.slang"
#include "Common/Helper.slang"

// Unified Light Pass — single pass with switch/case on Shading Model ID
// Reads from unified GBuffer:
//   RT0: (position.xyz, roughness)       R16G16B16A16_SFLOAT
//   RT1: (normal.xyz,   ao)              R16G16B16A16_SFLOAT
//   RT2: (albedo.rgb,   metallic/spec)   R8G8B8A8_UNORM
//   RT3: shadingModelID                  R8_UNORM (id/255.0)
//
// Shading Model IDs:
//   0 = background (no shading)
//   1 = PBR (Cook-Torrance BRDF)
//   2 = Phong (Blinn-Phong)

struct VertexInput{
    float3 pos : POSITION;
    float2 uv : TEXCOORD_UV;
};

struct VertexOutput{
    float4 sv_position : SV_Position;
    float2 uv : UV;
};

struct PushConstants
{
    float4x4 modelMat;
};
[[vk::push_constant]] PushConstants pc;


[shader("vertex")]
void vertMain(in VertexInput IN, out VertexOutput OUT)
{
    OUT.sv_position = float4(IN.pos, 1.0);
    OUT.uv = IN.uv;
}


// ── UBO definitions ──

struct FrameData{
    vec3 viewPos;
    mat4 viewMatrix;
    mat4 projMatrix;
};

struct DirectionalLight{
    vec3 dir;
    vec3 color;
    float intensity;
    float4x4 shadowMatrices[MAX_DIRECTIONAL_CASCADES];
    float4 cascadeSplits;
    uint cascadeCount;
    float bias;
    float normalBias;
    uint shadowFilter;
    float shadowTexelSize;
};

// The tier seam for point/spot shadows: the frontier build binds one cube array
// and picks the cube with the coordinate's w, which GLES/WebGL2 cannot do (no
// samplerCubeArray, no dynamic sampler-array indexing). A compatible build
// replaces this one function with per-face sampling and a constant index; every
// caller stays put. Keep this the only place that spells the array access.
float sampleShadowCubeArray(vec3 sampleDir, uint lightIndex)
{
    return uLightInstanceCubeArray.Sample(float4(sampleDir, float(lightIndex))).x;
}

// One light instance: omni or spot. Both shade through the same loop;
// spots apply the cone factor on top.
struct LightInstance{
    vec3 pos;
    vec3 color;
    float intensity;
    float farPlane;
    vec3 spotDir;
    float innerCos;
    float outerCos;
    uint kind;
    /// Slice this light owns in uSpotShadowMap, or -1 when the View gave it
    /// none (then a spot falls back to the cube path below).
    int spotShadowSlot;
};

// Point lights live in a storage buffer (binding 2,0): the per-frame count
// is dynamic -- no compile-time cap, no reserved-but-unused slots. The shadow
// cube array stays budget-sized; a light past the shadow budget carries
// farPlane == 0 and calculatePointShadow returns before sampling it.
struct LightData{
    DirectionalLight dirLight;
    bool hasDirLight;
    uint numLightInstances;
    float4x4 spotMatrices[MAX_SPOT_LIGHT_SHADOWS];
    float    spotShadowTexelSize;
    float    spotBias;
};

#ifndef YA_DEFERRED_PBR_ENABLE_IBL_DIFFUSE
    #define YA_DEFERRED_PBR_ENABLE_IBL_DIFFUSE 0
#endif

#ifndef YA_DEFERRED_PBR_ENABLE_IBL_SPECULAR
    #define YA_DEFERRED_PBR_ENABLE_IBL_SPECULAR 0
#endif

#ifndef YA_DEFERRED_ENABLE_SHADOW_MAPPING
    #define YA_DEFERRED_ENABLE_SHADOW_MAPPING 0
#endif

#ifndef YA_DEFERRED_ENABLE_POINT_LIGHT_SHADOW
#define YA_DEFERRED_ENABLE_POINT_LIGHT_SHADOW 0
#endif

static const float PBR_PREFILTER_MAX_REFLECTION_LOD = 4.0;

// ── PBR BRDF functions ──

float D_normalDistribution_GGX(vec3 N, vec3 H, float roughness)
{
    float a      = roughness*roughness;
    float a2     = a*a;
    float NdotH  = max(dot(N, H), 0.0);
    float NdotH2 = NdotH*NdotH;

    float num   = a2;
    float denom = (NdotH2 * (a2 - 1.0) + 1.0);
    denom = PI * denom * denom;

    return num / denom;
}

float G_geometrySchlickGGX(float NdotV, float roughness)
{
    float r = (roughness + 1.0);
    float k = (r*r) / 8.0;
    return NdotV / (NdotV * (1.0 - k) + k);
}

float G_geometrySmith(vec3 N, vec3 V, vec3 L, float roughness)
{
    float NdotV = max(dot(N, V), 0.0);
    float NdotL = max(dot(N, L), 0.0);
    return G_geometrySchlickGGX(NdotV, roughness) * G_geometrySchlickGGX(NdotL, roughness);
}

vec3 F_fresnelSchlick(float cosTheta, vec3 F0)
{
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}
vec3 F_fresnelSchlickRoughness(float cosTheta, vec3 F0, float roughness)
{
    return F0 + (max(vec3(1.0 - roughness), F0) - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}


// ── Shading functions ──

uint selectDirectionalCascade(vec3 worldPos)
{
    float viewDepth = max(-mul(uFrame.viewMatrix, float4(worldPos, 1.0)).z, 0.0);
    uint cascadeIndex = 0;
    for (uint i = 0; i + 1 < uLight.dirLight.cascadeCount; ++i) {
        if (viewDepth > uLight.dirLight.cascadeSplits[i]) {
            cascadeIndex = i + 1;
        }
    }
    return min(cascadeIndex, max(uLight.dirLight.cascadeCount, 1u) - 1u);
}

float filterDirectionalShadow(float2 uv, uint cascadeIndex, float compareDepth, float bias)
{
    return shadowPcfCompare(uDirectionalLightShadowMap, uv, cascadeIndex, compareDepth, bias,
                            uLight.dirLight.shadowTexelSize, uLight.dirLight.shadowFilter);
}

float calculateDirectionalShadow(vec3 worldPos, vec3 norm, vec3 lightDir)
{
#if !YA_DEFERRED_ENABLE_SHADOW_MAPPING
    // No shadow map at all means nothing is known to occlude this light. This
    // function returns the *lit* factor (1 = fully lit), so the fallback has to
    // be 1: returning 0 multiplied the directional light to nothing.
    return 1.0;
#else
    vec3 biasedWorldPos = worldPos + normalize(norm) * uLight.dirLight.normalBias;
    uint cascadeIndex = selectDirectionalCascade(worldPos);
    float4 fragLightSpacePos = mul(uLight.dirLight.shadowMatrices[cascadeIndex], float4(biasedWorldPos, 1.0));
    float w = fragLightSpacePos.w;
    if (abs(w) < 1e-6) {
        return 1.0;
    }

    float3 projCoords = fragLightSpacePos.xyz / w;
    float2 uv = projCoords.xy * 0.5 + 0.5;
    float curDepth = projCoords.z;

    if (curDepth < 0.0 || curDepth > 1.0) {
        float curDepth01 = curDepth * 0.5 + 0.5;
        if (curDepth01 >= 0.0 && curDepth01 <= 1.0) {
            curDepth = curDepth01;
        }
    }

    // Outside the cascade's frustum there is no shadow information: a fragment
    // that the cascade does not cover is *not* occluded. This used to return 0,
    // which darkened every pixel outside the cascade square -- a whole lit
    // floor minus a block of "shadow" is what that looks like.
    if (curDepth <= 0.0 || curDepth >= 1.0 || uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
        return 1.0;
    }

    float NdotL = clamp(dot(normalize(norm), lightDir), 0.0, 1.0);
    float bias = uLight.dirLight.bias * lerp(3.0, 1.0, NdotL);
    if (uLight.dirLight.cascadeCount > 1) {
        bias /= max(uLight.dirLight.cascadeSplits[cascadeIndex] * 0.5, 1.0);
    }
    return filterDirectionalShadow(uv, cascadeIndex, curDepth, bias);
#endif
}

float calculateLightInstanceShadow(uint lightIndex, vec3 worldPos)
{
#if !YA_DEFERRED_ENABLE_SHADOW_MAPPING || !YA_DEFERRED_ENABLE_POINT_LIGHT_SHADOW
    return 0.0;
#else
    // A spot the View gave a slice samples that slice. This is a 2D array with
    // a layer coordinate, which every tier has -- unlike the cube array below.
    const int spotSlot = uLightInstances[lightIndex].spotShadowSlot;
    if (uLightInstances[lightIndex].kind == LightInstanceKind::Spot && spotSlot >= 0) {
        float4 lightSpace = mul(uLight.spotMatrices[spotSlot], float4(worldPos, 1.0));
        if (abs(lightSpace.w) < 1e-6) {
            return 0.0;
        }
        float3 proj = lightSpace.xyz / lightSpace.w;
        float2 uv   = proj.xy * 0.5 + 0.5;
        if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0 || proj.z < 0.0 || proj.z > 1.0) {
            return 0.0;
        }
        return shadowPcfCompare(uSpotShadowMap, uv, uint(spotSlot), proj.z, uLight.spotBias,
                                uLight.spotShadowTexelSize, uLight.dirLight.shadowFilter);
    }

    vec3 sampleDir = worldPos - uLightInstances[lightIndex].pos;
    float currentDepth = length(sampleDir);
    if (currentDepth <= 0.0001 || uLightInstances[lightIndex].farPlane <= 0.0) {
        return 0.0;
    }

    float closestDepth = sampleShadowCubeArray(sampleDir, lightIndex);
    closestDepth *= uLightInstances[lightIndex].farPlane;
    float bias = clamp(uLight.dirLight.bias * uLightInstances[lightIndex].farPlane, 0.001, 0.02);
    return (currentDepth - bias) > closestDepth ? 1.0 : 0.0;
#endif
}

/// Cone attenuation for spot lights; omni lights pass through untouched.
/// Spots carry farPlane == 0 this line (no shadow maps yet -- R2), so the
/// shadow term short-circuits before sampling the cube array.
float spotConeFactor(uint lightIndex, vec3 L)
{
    if (uLightInstances[lightIndex].kind == LightInstanceKind::Omni) {
        return 1.0;
    }
    float theta = dot(-L, normalize(uLightInstances[lightIndex].spotDir));
    return smoothstep(uLightInstances[lightIndex].outerCos, uLightInstances[lightIndex].innerCos, theta);
}

// MARK: PBR
vec3 shadePBR(in vec3 worldPos,in vec3 N, in vec3 V, in vec3 albedo, float metallic, float roughness, float ao)
{
    vec3 F0 = lerp(vec3(0.04), albedo, metallic);
    vec3 Lo = vec3(0.0);

    // Directional light
    if (uLight.hasDirLight)
    {
        // per-light radiance
        vec3 L = normalize(-uLight.dirLight.dir);
        vec3 H = normalize(V + L);
        vec3 radiance = uLight.dirLight.color * uLight.dirLight.intensity;
        float shadow = calculateDirectionalShadow(worldPos, N, L);

        // Cook-Torrance BRDF
        float NDF = D_normalDistribution_GGX(N, H, roughness);
        float G   = G_geometrySmith(N, V, L, roughness);
        vec3 F    = F_fresnelSchlick(max(dot(H, V), 0.0), F0);

        vec3 kD = (vec3(1.0) - F) * (1.0 - metallic);
        vec3 specular = (NDF * G * F) / (4.0 * max(dot(N, V), 0.0) * max(dot(N, L), 0.0) + 0.0001);

        Lo += (1.0 - shadow) * (kD * albedo / PI + specular) * radiance * max(dot(N, L), 0.0);
    }

    // Point lights
    for (int i = 0; i < uLight.numLightInstances; ++i)
    {
        // per-light radiance
        vec3 L = normalize(uLightInstances[i].pos - worldPos);
        vec3 H = normalize(V + L);
        float dist = length(uLightInstances[i].pos - worldPos);
        // raw light
        vec3 radiance = uLightInstances[i].color * uLightInstances[i].intensity 
                        / (dist * dist);
        radiance *= spotConeFactor(i, L);
        float shadow = calculateLightInstanceShadow(i, worldPos);

        // Cook-Torrance BRDF
        float NDF = D_normalDistribution_GGX(N, H, roughness);
        float G   = G_geometrySmith(N, V, L, roughness);
        vec3 F    = F_fresnelSchlick(max(dot(H, V), 0.0), F0);

        vec3 kS = F;
        vec3 kD =  vec3(1.0) - kS; // 能量守恒, 除非自发光
        kD =  kD *(1.0 - metallic);

        vec3 numerator = NDF* G* F;
        float denominator = 4.0 * max(dot(N,V), 0.0) * max(dot(N,L), 0.0) + 0.000001;
        vec3 specular = numerator / denominator;

        Lo += (1.0 - shadow) * (kD * albedo / PI + specular) * radiance * max(dot(N, L), 0.0);
    }

    // ambient lighting(IBL)
    float NdotV = max(dot(N, V), 0.0);
    vec3 kS = F_fresnelSchlickRoughness(NdotV, F0, roughness);
    vec3 kD = vec3(1.0) - kS;
    kD *= 1.0 - metallic;

    vec3 diffuseIBL = vec3(0.0);
    vec3 specularIBL = vec3(0.0);

#if YA_DEFERRED_PBR_ENABLE_IBL_DIFFUSE
    vec3 irradiance = uTexPBRIrradianceCubemap.Sample(N).rgb;
    diffuseIBL = kD * irradiance * albedo;
#endif

#if YA_DEFERRED_PBR_ENABLE_IBL_SPECULAR
    vec3 R = reflect(-V, N);
    vec3 prefilteredColor = uTexPBRPrefilterMap.SampleLevel(R, roughness * PBR_PREFILTER_MAX_REFLECTION_LOD).rgb;
    vec2 envBRDF = uTexPBRBrdfLUT.Sample(vec2(NdotV, roughness)).rg;
    // vec2 envBRDF = uTexPBRBrdfLUT.Sample(vec2(roughness, NdotV)).rg;
    specularIBL = prefilteredColor * (kS * envBRDF.x + envBRDF.y);
#endif

    vec3 ambient = (diffuseIBL + specularIBL) * ao;

    return ambient + Lo;
}

// MARK: Phong
vec3 shadePhong(vec3 worldPos, vec3 N, vec3 V, vec3 albedo, float specIntensity, float shininess , float reflectRatio, float ao)
{
    const float ambientFactor = 0.03;
    vec3 light = 0;

    vec3 R =  vec3(0);
    if (reflectRatio>0)
    {
        vec3 I = normalize(V);
        vec3 reflectDir = reflect(I, N);
        R = uTexSkyBoxMap.Sample(reflectDir).xyz;
        R *= specIntensity * ao;
    }

    // Directional light — Blinn-Phong
    if(uLight.hasDirLight){
        vec3 lightDir   = normalize(-uLight.dirLight.dir);
        float diff      = max(dot(lightDir, N), 0.0);
        vec3 halfwayDir = normalize(lightDir + V);
        float spec      = pow(max(dot(N, halfwayDir), 0.0),shininess);
        float shadow    = calculateDirectionalShadow(worldPos, N, lightDir);

        vec3 radiance = uLight.dirLight.color * uLight.dirLight.intensity;
        vec3 ambient  = albedo * radiance * ambientFactor * ao;
        vec3 diffuse  = diff * albedo * radiance;
        vec3 specular = specIntensity * spec * radiance;
        light += ambient + (1.0 - shadow) * (diffuse + specular);
    }

    for(uint i = 0; i< uLight.numLightInstances; ++i)
    {
        vec3  lightDir   = normalize(uLightInstances[i].pos - worldPos);
        float diff      = max(dot(lightDir, N), 0.0);
        vec3  halfwayDir = normalize(lightDir + V);
        float spec      = pow(max(dot(N, halfwayDir), 0.0),shininess);
        float shadow    = calculateLightInstanceShadow(i, worldPos);

        float dist = length(uLightInstances[i].pos - worldPos);
        vec3 radiance = uLightInstances[i].color * uLightInstances[i].intensity / (dist * dist);
        radiance *= spotConeFactor(i, lightDir);

        vec3 ambient  = albedo * radiance * ambientFactor * ao;
        vec3 diffuse  = diff * albedo * radiance;
        vec3 specular = specIntensity * spec * radiance;
        light += ambient + (1.0 - shadow) * (diffuse + specular);
    }


    return light + R;
}


// ── Descriptor bindings ──

[[vk::binding(0,0)]] ConstantBuffer<FrameData,Std140DataLayout> uFrame;
[[vk::binding(1,0)]] ConstantBuffer<LightData,Std140DataLayout> uLight;
[[vk::binding(2,0)]] StructuredBuffer<LightInstance> uLightInstances;

[[vk::binding(0,1)]] Sampler2D uTexRT0; // RT0: (position.xyz, roughness/shininess)
[[vk::binding(1,1)]] Sampler2D uTexRT1; // RT1: (normal.xyz, ao/reflectRatio)
[[vk::binding(2,1)]] Sampler2D uTexRT2; // RT2: (albedo.rgb, metallic/specIntensity)
[[vk::binding(3,1)]] Sampler2D uTexRT3; // RT3: shadingModelID
[[vk::binding(4,1)]] Sampler2D uTexSSAO; // SSAO factor in R

[[vk::binding(0,2)]] SamplerCube uTexSkyBoxMap; // skybox -> preFilteredEnvironmentMap
[[vk::binding(1,2)]] SamplerCube uTexPBRIrradianceCubemap; 
[[vk::binding(2,2)]] SamplerCube uTexPBRPrefilterMap;  
[[vk::binding(3,2)]] Sampler2D   uTexPBRBrdfLUT;  

[[vk::binding(0,3)]] Sampler2DArray uDirectionalLightShadowMap;
[[vk::binding(1,3)]] SamplerCubeArray uLightInstanceCubeArray;
[[vk::binding(2,3)]] Sampler2DArray uSpotShadowMap;



struct FragmentOutput{
    vec4 color : SV_Target;
};

[shader("fragment")]
void fragMain(in VertexOutput IN, out FragmentOutput OUT)
{
    // RT3 is the branch selector; keep it outside so the remaining RT fetches stay per-model.
    float smRaw = uTexRT3.Sample(IN.uv).r;
    uint shadingModelID = uint(smRaw * 255.0 + 0.5);

    vec4 rt0 = uTexRT0.Sample(IN.uv);
    vec4 rt1 = uTexRT1.Sample(IN.uv);
    vec4 rt2 = uTexRT2.Sample(IN.uv);

    vec3 color = vec3(0.0);

    switch (shadingModelID) {
    case 1: // PBR
    {
        vec3 worldPos = rt0.rgb;
        vec3 N        = normalize(rt1.rgb);
        vec3 V        = normalize(uFrame.viewPos - worldPos);
        vec3 albedo   = rt2.rgb;

        float metallic  = rt2.a;
        float roughness = rt0.a;
        float ao        = rt1.a * uTexSSAO.Sample(IN.uv).r;
        color = shadePBR(worldPos, N, V, albedo, metallic, roughness, ao);
        break;
    }
    case 2: // Phong
    {
        vec3 worldPos = rt0.rgb;
        vec3 N        = normalize(rt1.rgb);
        vec3 V        = normalize(uFrame.viewPos - worldPos);
        vec3 albedo   = rt2.rgb;

        float shininess     = rt0.a;
        float specIntensity = rt2.a;
        float reflectRatio  = rt1.a;
        float ao            = uTexSSAO.Sample(IN.uv).r;
        color = shadePhong(worldPos, N, V, albedo, specIntensity, shininess, reflectRatio, ao);
        break;
    }
    case 3: // Unlit — direct albedo output, no lighting
    {
        vec4 rt2 = uTexRT2.Sample(IN.uv);
        color = rt2.rgb;
        break;
    }
    default:
        // ID=0: background — no shading, keep black
        discard;
    }

    OUT.color = vec4(color, 1.0);
}

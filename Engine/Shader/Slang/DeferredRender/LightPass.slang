#include "Common/Limits.slang"
#include "Common/LightInstance.slang"
#include "Common/ShadowPcf.slang"
#include "Common/DirectionalShadow.slang"
#include "Common/SpotShadowSampling.slang"
#include "Common/PointShadow.slang"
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
    float4 cascadeTexelWorld;
    // Depth window per cascade, in world units. The bias law needs it to turn a
    // texel count into a fraction of this cascade own depth range.
    float4 cascadeDepthRange;
    uint cascadeCount;
    float biasTexels;
    float normalBiasTexels;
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

// How many lights the buffer holds. Slang here has no .Length on a structured
// buffer, so the count comes from the resource's own dimensions -- still the
// buffer's length, not a second copy of it in another struct.
uint lightInstanceCount()
{
    uint count;
    uint stride;
    uLightInstances.GetDimensions(count, stride);
    return count;
}

// One binding per light category. The directional light (binding 1,0) carries
// its own shadow parameters and its own presence flag; the instanced lights
// (binding 2,0) are a storage buffer that states its own length, so no struct
// here carries another buffer's count. A light the View gave no map carries
// shadow.mapIndex == -1 and the shadow term returns before sampling.
struct DirectionalLightState{
    DirectionalLight dirLight;
    bool hasDirLight;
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

float filterDirectionalShadow(float2 uv, uint cascadeIndex, float compareDepth, float bias)
{
    return shadowPcf(uDirectionalLightShadowMap, uv, cascadeIndex, compareDepth, bias,
                     uDirectionalLight.dirLight.shadowTexelSize, uDirectionalLight.dirLight.shadowFilter);
}

float sampleDirectionalCascade(vec3 worldPos, vec3 norm, vec3 lightDir, uint cascadeIndex)
{
    // The offset is sized by the cascade texel, so it cannot be applied before the
    // cascade is known.
    vec3 biasedWorldPos = directionalNormalOffsetWorld(
        worldPos, norm, uDirectionalLight.dirLight.normalBiasTexels, uDirectionalLight.dirLight.cascadeTexelWorld[cascadeIndex]);
    float4 fragLightSpacePos = mul(uDirectionalLight.dirLight.shadowMatrices[cascadeIndex], float4(biasedWorldPos, 1.0));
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

    float bias = directionalSlackDepth(norm, lightDir, uDirectionalLight.dirLight.biasTexels,
                                    uDirectionalLight.dirLight.cascadeTexelWorld[cascadeIndex],
                                    uDirectionalLight.dirLight.cascadeDepthRange[cascadeIndex]);
    return shadowPcf(uDirectionalLightShadowMap, uv, cascadeIndex, curDepth, bias,
                     uDirectionalLight.dirLight.shadowTexelSize, uDirectionalLight.dirLight.shadowFilter);
}

float calculateDirectionalShadow(vec3 worldPos, vec3 norm, vec3 lightDir)
{
#if !YA_DEFERRED_ENABLE_SHADOW_MAPPING
    // Nothing is known to occlude this light. This function returns the shadow
    // factor (1 = occluded) and every caller multiplies by (1 - shadow), so the
    // fallback is 0.
    return 0.0;
#else
    if (uDirectionalLight.dirLight.cascadeCount == 0) {
        // The light casts nothing: the switch is off, so there is no map to read.
        return 0.0;
    }
    float viewDepth = max(-mul(uFrame.viewMatrix, float4(worldPos, 1.0)).z, 0.0);
    CascadeSample cascade = selectDirectionalCascadeBlend(viewDepth, uDirectionalLight.dirLight.cascadeSplits, uDirectionalLight.dirLight.cascadeCount);

    float shadow = sampleDirectionalCascade(worldPos, norm, lightDir, cascade.primary);
    if (cascade.blend > 0.0) {
        float coarse = sampleDirectionalCascade(worldPos, norm, lightDir, cascade.secondary);
        shadow = lerp(shadow, coarse, cascade.blend);
    }
    return shadow;
#endif
}


float calculateLightInstanceShadow(uint lightIndex, vec3 worldPos)
{
#if !YA_DEFERRED_ENABLE_SHADOW_MAPPING || !YA_DEFERRED_ENABLE_POINT_LIGHT_SHADOW
    return 0.0;
#else
    const LightInstance light = uLightInstances[lightIndex];
    if (light.shadow.mapIndex < 0) {
        return 0.0;
    }
    // A spot the View gave a slice samples that slice. This is a 2D array with
    // a layer coordinate, which every tier has -- unlike the cube array below.
    if (light.kind == LightInstanceKind::Spot) {
        float4 lightSpace = mul(light.shadow.viewProjection, float4(worldPos, 1.0));
        return spotShadowTerm(uSpotShadowMap, lightSpace, uint(light.shadow.mapIndex), light.shadow.bias,
                              light.shadow.texelSize, uDirectionalLight.dirLight.shadowFilter);
    }

    vec3 sampleDir = worldPos - light.position;
    float currentDepth = length(sampleDir);
    if (currentDepth <= 0.0001) {
        return 0.0;
    }

    float closestDepth = sampleShadowCubeArray(sampleDir, uint(light.shadow.mapIndex));
    closestDepth *= light.range;
    float bias = pointShadowSlackWorld(currentDepth, light.shadow.texelSize);
    return (currentDepth - bias) > closestDepth ? 1.0 : 0.0;
#endif
}

/// Cone attenuation for spot lights; omni lights pass through untouched.
/// The cone reads the authored angles only: a spot's range and its shadow map
/// are separate statements.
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
    if (uDirectionalLight.hasDirLight)
    {
        // per-light radiance
        vec3 L = normalize(-uDirectionalLight.dirLight.dir);
        vec3 H = normalize(V + L);
        vec3 radiance = uDirectionalLight.dirLight.color * uDirectionalLight.dirLight.intensity;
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
    for (uint i = 0; i < lightInstanceCount(); ++i)
    {
        // per-light radiance
        vec3 L = normalize(uLightInstances[i].position - worldPos);
        vec3 H = normalize(V + L);
        float dist = length(uLightInstances[i].position - worldPos);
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
    if(uDirectionalLight.hasDirLight){
        vec3 lightDir   = normalize(-uDirectionalLight.dirLight.dir);
        float diff      = max(dot(lightDir, N), 0.0);
        vec3 halfwayDir = normalize(lightDir + V);
        float spec      = pow(max(dot(N, halfwayDir), 0.0),shininess);
        float shadow    = calculateDirectionalShadow(worldPos, N, lightDir);

        vec3 radiance = uDirectionalLight.dirLight.color * uDirectionalLight.dirLight.intensity;
        vec3 ambient  = albedo * radiance * ambientFactor * ao;
        vec3 diffuse  = diff * albedo * radiance;
        vec3 specular = specIntensity * spec * radiance;
        light += ambient + (1.0 - shadow) * (diffuse + specular);
    }

    for(uint i = 0; i< lightInstanceCount(); ++i)
    {
        vec3  lightDir   = normalize(uLightInstances[i].position - worldPos);
        float diff      = max(dot(lightDir, N), 0.0);
        vec3  halfwayDir = normalize(lightDir + V);
        float spec      = pow(max(dot(N, halfwayDir), 0.0),shininess);
        float shadow    = calculateLightInstanceShadow(i, worldPos);

        float dist = length(uLightInstances[i].position - worldPos);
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
[[vk::binding(1,0)]] ConstantBuffer<DirectionalLightState,Std140DataLayout> uDirectionalLight;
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

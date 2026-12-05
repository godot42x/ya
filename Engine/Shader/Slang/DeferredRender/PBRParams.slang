#pragma once

#include "Common/Helper.slang"
#include "Common/MaterialParams.slang"
#include "Common/MaterialSurface.slang"

// Shared PBR material declaration. The deferred GBuffer pass and the forward-lit
// pass describe the same material UBO, so the texture-slot enum, the per-texture
// parameters and the parameter block live here exactly once; both shaders include
// this file instead of keeping a local copy. The generated <stem>.slang.h for each
// consumer still contains its own C++ copy of PBRParamsData (they are separate
// modules); ForwardViewLitPasses static_asserts that the two copies agree on
// every field offset and on the total size.

enum ETextureSlot
{
    Albedo            = 0,
    Normal            = 1,
    Metallic          = 2,
    Roughness         = 3,
    AO                = 4,
    MetallicRoughness = 5,
    Emissive          = 6,
    Count             = 7,
};

struct TextureParams
{
    bool  bEnable;
    float rotationRadius;
    vec2  translation;
    vec2  scale;
};

// Authoring defaults are the field initializers: the generator projects this
// declaration into FPBRFamilyParams, so a default cannot drift between the
// document schema and the material family. Texture slots are derived from the
// enum above (Albedo -> albedoSlot, AO -> aoSlot, ...).
[YaMaterialParams]
struct PBRParamsData
{
    vec3       albedo = vec3(1.0);
    float      metallic = 0.0;
    float      roughness = 0.5;
    float      ao = 1.0;
    vec3       emissiveFactor = vec3(0.0);
    float      alphaCutoff = 0.5;
    EAlphaMode alphaMode = EAlphaMode::OPAQUE;
    float      opacity = 1.0;
    TextureParams textures[(int)ETextureSlot::Count];
};

// Render-state fields live in the document schema but not in the GPU UBO.
[YaMaterialAuthoring]
struct PBRParamsAuthoring
{
    bool doubleSided = false;
};

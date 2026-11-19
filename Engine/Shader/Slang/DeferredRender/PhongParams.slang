#pragma once

#include "Common/Helper.slang"
#include "Common/MaterialParams.slang"

// Shared Phong material declaration. The deferred GBuffer pass and the
// forward-lit pass describe the same material UBO, so the texture-slot enum,
// the per-texture parameters and the parameter block live here exactly once.
// Both shaders include this file instead of keeping a local copy.

enum ETextureSlot
{
    Diffuse    = 0,
    Specular   = 1,
    Reflection = 2,
    Normal     = 3,
    Count      = 4,
};

// Document-side alpha modes; same names and values as the other families so a
// document, an importer and the inspector speak one surface vocabulary.
[YaMaterialEnum]
enum EAlphaMode : int
{
    OPAQUE = 0,
    MASK   = 1,
    BLEND  = 2,
};

struct TextureParams
{
    bool bEnable;
    mat3 uvTransform;
};

// Authoring defaults are the field initializers: the generator projects this
// declaration into FPhongFamilyParams. Texture slots are derived from the enum
// above (Diffuse -> diffuseSlot, ...).
[YaMaterialParams]
struct PhongParamsData
{
    vec3  ambient = vec3(1.0);
    vec3  diffuse = vec3(1.0);
    vec3  specular = vec3(1.0);
    float shininess = 32.0;
    float      alphaCutoff = 0.5;
    EAlphaMode alphaMode = EAlphaMode::OPAQUE;
    float      opacity = 1.0;
    TextureParams textures[ETextureSlot::Count];
};

// Render-state fields live in the document schema but not in the GPU UBO.
[YaMaterialAuthoring]
struct PhongParamsAuthoring
{
    bool doubleSided = false;
};

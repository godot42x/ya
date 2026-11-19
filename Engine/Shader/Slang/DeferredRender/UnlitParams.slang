#pragma once

#include "Common/Helper.slang"
#include "Common/MaterialParams.slang"

// Shared Unlit material declaration. The deferred GBuffer pass and the forward
// unlit pass describe the same material UBO, so the texture-slot enum, the
// per-texture parameters and the parameter block live here exactly once.

enum ETextureSlot
{
    BaseColor0 = 0,
    BaseColor1 = 1,
    Count      = 2,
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
// declaration into FUnlitFamilyParams. Texture slots are derived from the enum
// above (BaseColor0 -> baseColor0Slot, ...).
[YaMaterialParams]
struct UnlitParamsData
{
    vec3  baseColor0 = vec3(1.0);
    vec3  baseColor1 = vec3(1.0);
    float mixValue = 0.5;
    float      alphaCutoff = 0.5;
    EAlphaMode alphaMode = EAlphaMode::OPAQUE;
    float      opacity = 1.0;
    TextureParams textures[ETextureSlot::Count];
};

// Render-state fields live in the document schema but not in the GPU UBO.
[YaMaterialAuthoring]
struct UnlitParamsAuthoring
{
    bool doubleSided = false;
};

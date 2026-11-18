#pragma once

#include "Core/Api.h"
#include "Core/Common/TextureSlot.h"
#include "Core/Reflection/Reflection.h"

#include <glm/glm.hpp>

#include <string>

// Reflected authoring params for the built-in families. These live in
// Resource/Core because .ya.material.json parsing (including ya asset check)
// must know the schema without linking Render3D. The structs are generated
// from the Slang declarations; GPU encoders stay in Render3D.
#include "DeferredRender.PBRParams.authoring.h"
#include "DeferredRender.PhongParams.authoring.h"
#include "DeferredRender.UnlitParams.authoring.h"

/// The one list of built-in families. X(ParamsType, MaterialStem) is expanded
/// by the asset-side registry (params only) and by Render3D (params + factory
/// creator), so the two layers cannot drift into separate family lists.
#define YA_BUILTIN_MATERIAL_FAMILIES(X) \
    X(FPBRFamilyParams, PBR);           \
    X(FPhongFamilyParams, Phong);       \
    X(FUnlitFamilyParams, Unlit);

namespace ya
{

YA_RESOURCE_CORE_API void registerBuiltinMaterialFamilies();

} // namespace ya

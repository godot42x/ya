#pragma once

#include "Core/Api.h"
#include "Core/Reflection/Reflection.h"
#include "Resource/Core/Material/MaterialFamilies.h"

#include <string>

namespace ya
{

/// Import settings shared by every model source importer (.gltf/.glb and the
/// Assimp-backed .obj/.fbx/.dae). One reflected schema, so the import service
/// fills defaults and rejects unknown keys in one place.
struct FModelImportSettings
{
    YA_REFLECT_BEGIN(FModelImportSettings)
    YA_REFLECT_FIELD(materialFamily)
    YA_REFLECT_FIELD(flipTextureV)
    YA_REFLECT_END()

    std::string materialFamily = FPBRFamilyParams::familyName;
    bool        flipTextureV   = false;
};

} // namespace ya

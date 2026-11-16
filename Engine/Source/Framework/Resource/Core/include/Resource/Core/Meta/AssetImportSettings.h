#pragma once

#include "Core/Api.h"
#include "Core/Reflection/Reflection.h"

#include <string>

namespace ya
{

/// Reflected settings shared by the texture importer and the runtime's sidecar
/// reader. Empty strings mean "derive from the source"; the reflected default
/// instance is the single authority for those defaults.
struct YA_RESOURCE_CORE_API FTextureImportSettings
{
    YA_REFLECT_BEGIN_NAMED(FTextureImportSettings, "TextureImportSettings")
    YA_REFLECT_FIELD(colorSpace)
    YA_REFLECT_FIELD(sourceKind)
    YA_REFLECT_FIELD(decodePrecision)
    YA_REFLECT_FIELD(channelPolicy)
    YA_REFLECT_FIELD(preferredFormat)
    YA_REFLECT_FIELD(generateMips)
    YA_REFLECT_END()

    std::string colorSpace;
    std::string sourceKind;
    std::string decodePrecision;
    std::string channelPolicy;
    std::string preferredFormat;
    bool        generateMips = true;
};

} // namespace ya

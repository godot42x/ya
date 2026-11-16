#pragma once

#include "Core/Api.h"
#include "Resource/Core/Material/MaterialFamilies.h"

#include <functional>
#include <string>
#include <string_view>

namespace ya
{

struct Material;

/// One encoder turns effective family params into a MaterialFactory instance.
/// The renderer owns the returned material and destroys it only at a frame
/// boundary, never while a recorded frame may still reference it.
using FnMaterialFamilyEncoder = std::function<Material*(const void* effectiveParams, const std::string& label)>;

/// Updates an existing Material in place when it is the family's concrete type.
/// False means the pointer belongs to another family and must be replaced.
using FnMaterialFamilyUpdater = std::function<bool(const void* effectiveParams, Material* material)>;

class YA_RENDER_3D_API FMaterialFamilyEncoderRegistry
{
  private:
    struct Entry
    {
        std::string             family;
        FnMaterialFamilyEncoder encoder;
        FnMaterialFamilyUpdater updater;
    };

    std::vector<Entry> _encoders;

  public:
    static FMaterialFamilyEncoderRegistry& instance();

    void registerEncoder(std::string family, FnMaterialFamilyEncoder encoder, FnMaterialFamilyUpdater updater = {});
    [[nodiscard]] const FnMaterialFamilyEncoder* find(std::string_view family) const;
    [[nodiscard]] const FnMaterialFamilyUpdater* findUpdater(std::string_view family) const;
};

/// Registers the Render3D GPU encoders. Family params themselves register in
/// Resource/Core, so document parsing works without linking Render3D.
YA_RENDER_3D_API void registerBuiltinMaterialFamilyEncoders();

} // namespace ya


#pragma once

#include "Core/Base.h"

namespace ya
{
struct IAsset
{
    virtual ~IAsset() = default;

    [[nodiscard]] virtual const std::string &getName() const     = 0;
    [[nodiscard]] virtual const std::string &getFilepath() const = 0;
};


// Maps an asset-type name to the factory that builds its editor-side
// IAsset. Distinct from the content-root catalog (ya::AssetRegistry).
struct AssetFactoryRegistry
{
    std::unordered_map<FName, std::function<stdptr<IAsset>()>> _registry;

    void                         init() {}
    static AssetFactoryRegistry &get();

    void registerAssetType(FName type, std::function<stdptr<IAsset>()> factoryFunction);

    stdptr<IAsset> createAssetFromExtension(FName type) const
    {
        auto it = _registry.find(type);
        if (it != _registry.end())
        {
            return it->second();
        }
        return nullptr;
    }
};

} // namespace ya
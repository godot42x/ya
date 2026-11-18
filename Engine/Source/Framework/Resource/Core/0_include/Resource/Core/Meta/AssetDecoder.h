#pragma once

#include "Core/Api.h"
#include "Core/Common/AssetSlot.h"
#include "Resource/Core/Meta/AssetRegistry.h"
#include "Resource/Core/Meta/DerivedCache.h"

#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace ya
{

/// One resolved load request. The generic resolver has already chosen between
/// the packaged source and a Derived generation; a decoder only turns that
/// payload into a typed slot and never inspects concrete asset types itself.
struct FAssetDecodeRequest
{
    const AssetRecord*     record = nullptr;
    const FDerivedProduct* product = nullptr;
    std::filesystem::path  payloadPath;
    std::string            sourcePath;
    std::string            effectiveSettingsHash;
    bool                   bSource = false;
};

using AssetDecoder = std::function<AssetSlotHandle(const FAssetDecodeRequest&)>;

struct AssetDecoderEntry
{
    std::string  key;
    AssetDecoder decoder;
};

class YA_RESOURCE_CORE_API AssetDecoderRegistry
{
  private:
    mutable std::mutex            _mutex;
    std::vector<AssetDecoderEntry> _formatDecoders;
    std::vector<AssetDecoderEntry> _typeDecoders;

  public:
    static AssetDecoderRegistry& get();

    /// Source/Derived products dispatch by manifest format ("image-v1", ...).
    void registerFormatDecoder(std::string format, AssetDecoder decoder);
    /// Transitional source assets that have no Derived product yet (Model)
    /// dispatch by their registered asset type name.
    void registerTypeDecoder(std::string typeName, AssetDecoder decoder);

    [[nodiscard]] AssetSlotHandle decode(const AssetRecord& record, std::string_view sourcePath,
                                         bool bPackaged, std::string& error) const;
};

} // namespace ya

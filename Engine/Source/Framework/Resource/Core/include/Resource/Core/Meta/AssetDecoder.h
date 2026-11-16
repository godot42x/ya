#pragma once

#include "Core/Api.h"
#include "Resource/Core/Meta/DerivedCache.h"

#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace ya
{

/// Decoder contract: map a Derived product to the file the GPU loader opens.
using AssetDecoder = std::function<bool(const FDerivedProduct&, const std::filesystem::path& input,
                                        std::filesystem::path& output, std::string& error)>;

class YA_RESOURCE_CORE_API AssetDecoderRegistry
{
  public:
    static AssetDecoderRegistry& get();

    void registerDecoder(std::string format, AssetDecoder decoder);
    [[nodiscard]] const AssetDecoder* find(std::string_view format) const;

  private:
    mutable std::mutex _mutex;
    std::vector<std::pair<std::string, AssetDecoder>> _decoders;
};

} // namespace ya

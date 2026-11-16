#include "Resource/Core/Meta/AssetDecoder.h"

#include <algorithm>

namespace ya
{

AssetDecoderRegistry& AssetDecoderRegistry::get()
{
    static AssetDecoderRegistry registry;
    return registry;
}

void AssetDecoderRegistry::registerDecoder(std::string format, AssetDecoder decoder)
{
    if (format.empty() || !decoder) return;
    std::lock_guard lock(_mutex);
    for (auto& [existing, existingDecoder] : _decoders) {
        if (existing == format) {
            existingDecoder = std::move(decoder);
            return;
        }
    }
    _decoders.emplace_back(std::move(format), std::move(decoder));
}

const AssetDecoder* AssetDecoderRegistry::find(std::string_view format) const
{
    std::lock_guard lock(_mutex);
    for (const auto& [existing, decoder] : _decoders) {
        if (existing == format) return &decoder;
    }
    return nullptr;
}

} // namespace ya

#pragma once

#include "Core/Api.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace ya
{

/// Stable 128-bit asset identity, distinct from the 64-bit entity UUID.
///
/// The only accepted text form is the canonical RFC 4122 v4 string
/// (36 lowercase hex characters, 8-4-4-4-12). Parsing rejects uppercase,
/// missing hyphens, a wrong version or variant, and the nil id. The value is a
/// plain byte array so it can be compared, hashed and stored without ambiguity.
struct YA_CORE_API AssetId
{
    static constexpr std::size_t kByteCount = 16;

    std::array<uint8_t, kByteCount> _bytes{};

    /// Random v4 id: 128 bits from std::random_device with the version and
    /// variant bits forced to 0100 and 10.
    [[nodiscard]] static AssetId generate();

    /// Parses the canonical text form. On success clears `error`; on failure
    /// leaves `out` untouched and reports why.
    [[nodiscard]] static bool parse(std::string_view text, AssetId& out, std::string& error);

    /// Canonical 36-character lowercase form.
    [[nodiscard]] std::string toString() const;

    [[nodiscard]] bool isNil() const;

    [[nodiscard]] bool operator==(const AssetId& other) const { return _bytes == other._bytes; }
    [[nodiscard]] bool operator!=(const AssetId& other) const { return _bytes != other._bytes; }
    [[nodiscard]] bool operator<(const AssetId& other) const { return _bytes < other._bytes; }
};

} // namespace ya

namespace std
{
template <> struct hash<ya::AssetId>
{
    std::size_t operator()(const ya::AssetId& id) const noexcept
    {
        // FNV-1a over the 16 bytes; identity only needs a stable distribution.
        std::size_t value = sizeof(std::size_t) == 8 ? 1469598103934665603ull : 2166136261u;
        for (uint8_t byte : id._bytes) {
            value ^= static_cast<std::size_t>(byte);
            value *= sizeof(std::size_t) == 8 ? 1099511628211ull : 16777619u;
        }
        return value;
    }
};
} // namespace std

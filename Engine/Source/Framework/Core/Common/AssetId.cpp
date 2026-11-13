#include "Core/Common/AssetId.h"

#include <cstdio>
#include <random>

namespace ya
{

namespace
{
constexpr char kHexDigits[] = "0123456789abcdef";

int hexValue(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

bool fail(std::string& error, const char* message)
{
    error = message;
    return false;
}
} // namespace

AssetId AssetId::generate()
{
    std::random_device device;
    std::array<uint8_t, kByteCount> bytes{};
    for (std::size_t i = 0; i < kByteCount; i += 4) {
        const uint32_t word = static_cast<uint32_t>(device());
        bytes[i + 0] = static_cast<uint8_t>(word & 0xFFu);
        bytes[i + 1] = static_cast<uint8_t>((word >> 8) & 0xFFu);
        bytes[i + 2] = static_cast<uint8_t>((word >> 16) & 0xFFu);
        bytes[i + 3] = static_cast<uint8_t>((word >> 24) & 0xFFu);
    }
    bytes[6] = static_cast<uint8_t>((bytes[6] & 0x0Fu) | 0x40u); // version 4
    bytes[8] = static_cast<uint8_t>((bytes[8] & 0x3Fu) | 0x80u); // variant 10
    AssetId id;
    id._bytes = bytes;
    return id;
}

bool AssetId::parse(std::string_view text, AssetId& out, std::string& error)
{
    error.clear();
    if (text.size() != 36) return fail(error, "asset id must be 36 characters");
    const std::size_t hyphens[] = {8, 13, 18, 23};
    std::size_t hyphenIndex   = 0;
    std::array<uint8_t, kByteCount> bytes{};
    std::size_t byteIndex = 0;
    int nibbleHigh = -1;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (hyphenIndex < 4 && i == hyphens[hyphenIndex]) {
            if (c != '-') return fail(error, "asset id must use hyphens at 8-4-4-4-12 positions");
            ++hyphenIndex;
            continue;
        }
        const int value = hexValue(c);
        if (value < 0) return fail(error, "asset id must be lowercase hexadecimal");
        if (nibbleHigh < 0) {
            nibbleHigh = value;
        } else {
            bytes[byteIndex++] = static_cast<uint8_t>((nibbleHigh << 4) | value);
            nibbleHigh = -1;
        }
    }
    if (byteIndex != kByteCount || nibbleHigh >= 0) return fail(error, "asset id has the wrong length");
    bool nil = true;
    for (uint8_t byte : bytes) nil = nil && byte == 0;
    if (nil) return fail(error, "asset id must not be nil");
    if ((bytes[6] & 0xF0u) != 0x40u) return fail(error, "asset id must be a version 4 UUID");
    if ((bytes[8] & 0xC0u) != 0x80u) return fail(error, "asset id must use the RFC 4122 variant");
    out._bytes = bytes;
    return true;
}

std::string AssetId::toString() const
{
    char buffer[37];
    std::size_t position = 0;
    for (std::size_t i = 0; i < kByteCount; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) buffer[position++] = '-';
        buffer[position++] = kHexDigits[(_bytes[i] >> 4) & 0x0Fu];
        buffer[position++] = kHexDigits[_bytes[i] & 0x0Fu];
    }
    buffer[position] = '\0';
    return std::string(buffer, position);
}

bool AssetId::isNil() const
{
    for (uint8_t byte : _bytes)
        if (byte != 0) return false;
    return true;
}

} // namespace ya

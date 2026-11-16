#include "Core/Common/Sha256.h"

#include "Core/Os/File.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <string>

namespace ya::sha256
{
namespace
{
constexpr std::array<uint32_t, 64> kRound = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

uint32_t rotateRight(uint32_t value, uint32_t bits) { return (value >> bits) | (value << (32u - bits)); }

void compress(std::array<uint32_t, 8>& state, const uint8_t* block)
{
    std::array<uint32_t, 64> words{};
    for (std::size_t i = 0; i < 16; ++i) {
        words[i] = (static_cast<uint32_t>(block[i * 4]) << 24u) |
                   (static_cast<uint32_t>(block[i * 4 + 1]) << 16u) |
                   (static_cast<uint32_t>(block[i * 4 + 2]) << 8u) |
                   static_cast<uint32_t>(block[i * 4 + 3]);
    }
    for (std::size_t i = 16; i < 64; ++i) {
        const uint32_t s0 = rotateRight(words[i - 15], 7) ^ rotateRight(words[i - 15], 18) ^ (words[i - 15] >> 3u);
        const uint32_t s1 = rotateRight(words[i - 2], 17) ^ rotateRight(words[i - 2], 19) ^ (words[i - 2] >> 10u);
        words[i] = words[i - 16] + s0 + words[i - 7] + s1;
    }

    uint32_t a = state[0];
    uint32_t b = state[1];
    uint32_t c = state[2];
    uint32_t d = state[3];
    uint32_t e = state[4];
    uint32_t f = state[5];
    uint32_t g = state[6];
    uint32_t h = state[7];
    for (std::size_t i = 0; i < 64; ++i) {
        const uint32_t s1 = rotateRight(e, 6) ^ rotateRight(e, 11) ^ rotateRight(e, 25);
        const uint32_t ch = (e & f) ^ (~e & g);
        const uint32_t t1 = h + s1 + ch + kRound[i] + words[i];
        const uint32_t s0 = rotateRight(a, 2) ^ rotateRight(a, 13) ^ rotateRight(a, 22);
        const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t t2 = s0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

std::string finish(std::array<uint32_t, 8> state)
{
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.resize(64);
    for (std::size_t i = 0; i < state.size(); ++i) {
        for (std::size_t byte = 0; byte < 4; ++byte) {
            const uint8_t value = static_cast<uint8_t>((state[i] >> (24u - byte * 8u)) & 0xffu);
            out[i * 8 + byte * 2]     = kHex[value >> 4u];
            out[i * 8 + byte * 2 + 1] = kHex[value & 0x0fu];
        }
    }
    return out;
}
} // namespace

std::string digest(std::string_view bytes)
{
    std::array<uint32_t, 8> state = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                                     0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};

    const uint64_t bitLength = static_cast<uint64_t>(bytes.size()) * 8u;
    std::size_t    offset    = 0;
    while (bytes.size() - offset >= 64) {
        compress(state, reinterpret_cast<const uint8_t*>(bytes.data() + offset));
        offset += 64;
    }

    std::array<uint8_t, 128> tail{};
    const std::size_t        remaining = bytes.size() - offset;
    if (remaining != 0) {
        std::memcpy(tail.data(), bytes.data() + offset, remaining);
    }
    tail[remaining] = 0x80u;
    const std::size_t padded = remaining < 56 ? 64 : 128;
    for (std::size_t i = 0; i < 8; ++i) {
        tail[padded - 1 - i] = static_cast<uint8_t>((bitLength >> (i * 8u)) & 0xffu);
    }
    compress(state, tail.data());
    if (padded == 128) {
        compress(state, tail.data() + 64);
    }
    return finish(state);
}

std::string digestFile(const std::filesystem::path& path, std::string& error)
{
    std::string bytes;
    error.clear();
    const Os::EFileReadResult result = Os::readFile(path, bytes, error);
    if (result != Os::EFileReadResult::Read) {
        if (error.empty()) {
            error = "cannot read '" + path.string() + "'";
        }
        return {};
    }
    return digest(bytes);
}

std::string prefixed(std::string_view hex)
{
    return "sha256:" + std::string(hex);
}

bool isLowerHexDigest(std::string_view hex)
{
    if (hex.size() != 64) {
        return false;
    }
    for (const char ch : hex) {
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) {
            return false;
        }
    }
    return true;
}

} // namespace ya::sha256

#pragma once

#include "Render3D/WorldProbe/WorldProbeSettings.h"

#include <cstdint>
#include <cstring>
#include <vector>

#include <glm/glm.hpp>

namespace ya
{

// ═══════════════════════════════════════════════════════════════════════════
// World-space voxel probe — CPU mirror of the GPU contract.
//
// The GPU half lives in Engine/Shader/Slang/WorldProbe/WorldProbeCommon.slang.
// Every constant here that the shader also knows is a compile-time assertion
// away from the shader header, so a layout change cannot be forgotten on one
// side: the generated header carries the same declarations.
// ═══════════════════════════════════════════════════════════════════════════

/// One open-addressing hash slot. The CPU reads these back after the device is
/// idle, so "readback" is the touched list plus the slots it names -- never the
/// whole table.
struct WorldProbeSlot
{
    uint32_t key         = 0xFFFFFFFFu;
    uint32_t count       = 0;
    uint32_t sumLumFixed = 0; // sum of luminance * kWorldProbeLumScale
    uint32_t minLumBits  = 0xFFFFFFFFu;
    uint32_t maxLumBits  = 0;
    uint32_t _pad        = 0;
};
static_assert(sizeof(WorldProbeSlot) == 24, "WorldProbeSlot must match the Slang struct (std430, 6 x uint32)");

/// Statistics buffer slots, mirroring WORLDPROBE_STAT_* in the shader.
enum class EWorldProbeStat : uint32_t
{
    AcceptedCount = 0,
    AcceptedMinY,
    AcceptedMaxY,
    AcceptedSumY,
    ValidCount,
    ValidMinY,
    ValidMaxY,
    ValidSumY,
    InsertFailures,
    TouchedOverflow,
    GroundBand,  // |y| <= 2 cm: the acceptance band
    AboveGround, // y > 2 cm (vertical geometry: box sides, walls)
    Count = 12,
};

inline constexpr uint32_t kWorldProbeEmptyKey    = 0xFFFFFFFFu;
inline constexpr float    kWorldProbeLumScale    = 100000.0f;
inline constexpr float    kWorldProbeYSumScale   = 1000.0f;
inline constexpr float    kWorldProbeGroundBandM = 0.02f;
inline constexpr int32_t  kWorldProbeCellYOrigin = 8;
inline constexpr int32_t  kWorldProbeCellXzLimit = 8192;

/// Cell coordinate -> the exact 32-bit key the table stores.
inline uint32_t worldProbePackKey(glm::i32vec3 cell)
{
    const uint32_t x = static_cast<uint32_t>(cell.x + kWorldProbeCellXzLimit) & 0x3FFFu;
    const uint32_t z = static_cast<uint32_t>(cell.z + kWorldProbeCellXzLimit) & 0x3FFFu;
    const uint32_t y = static_cast<uint32_t>(cell.y + kWorldProbeCellYOrigin) & 0xFu;
    return x | (z << 14u) | (y << 28u);
}

/// The key IS the coordinate, so unpacking needs no side table.
inline glm::i32vec3 worldProbeUnpackKey(uint32_t key)
{
    const int32_t x = static_cast<int32_t>(key & 0x3FFFu) - kWorldProbeCellXzLimit;
    const int32_t z = static_cast<int32_t>((key >> 14u) & 0x3FFFu) - kWorldProbeCellXzLimit;
    const int32_t y = static_cast<int32_t>((key >> 28u) & 0xFu) - kWorldProbeCellYOrigin;
    return {x, y, z};
}

/// Ordered float bits -> float. The shader stores min/max through this encoding
/// so that unsigned min/max is float min/max without float atomics.
inline float worldProbeUnorderFloat(uint32_t encoded)
{
    const uint32_t bits = (encoded & 0x80000000u) != 0u ? (encoded & 0x7FFFFFFFu) : ~encoded;
    float          value = 0.0f;
    static_assert(sizeof(float) == sizeof(uint32_t));
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

inline uint32_t worldProbeOrderFloat(float value)
{
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return (bits & 0x80000000u) != 0u ? ~bits : (bits | 0x80000000u);
}

/// What one capture observed on the CPU side, after the GPU readback.
struct WorldProbeFrameObservation
{
    struct Cell
    {
        glm::i32vec3 cell{0};
        float        lum        = 0.0f; // mean luminance of this cell this frame
        float        minLum     = 0.0f;
        float        maxLum     = 0.0f;
        uint32_t     pixelCount = 0;
    };

    struct Stats
    {
        uint32_t acceptedPixels  = 0; // pixels that passed the ground filter
        float    acceptedMinY    = 0.0f;
        float    acceptedMaxY    = 0.0f;
        float    acceptedMeanY   = 0.0f;
        uint32_t validPixels     = 0; // pixels with geometry, before the ground filter
        float    validMinY       = 0.0f;
        float    validMaxY       = 0.0f;
        float    validMeanY      = 0.0f;
        uint32_t insertFailures  = 0;
        uint32_t touchedOverflow = 0;
        /// Pixels whose reprojected world y landed inside [-2 cm, +2 cm]: the
        /// acceptance band. Read against `validPixels`, this is the statistic a
        /// wrong depth/projection convention cannot fake.
        uint32_t groundBandPixels = 0;
        /// Pixels above the band, i.e. the vertical geometry in the frame.
        uint32_t aboveGroundPixels = 0;
    };

    std::vector<Cell> cells;
    Stats             stats{};
};

} // namespace ya
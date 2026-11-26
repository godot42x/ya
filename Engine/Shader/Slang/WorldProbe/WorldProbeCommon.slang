#pragma once

// ═══════════════════════════════════════════════════════════════════════════
// World-space voxel probe — GPU-side contract
//
// One probe "capture" is two dispatches over the SAME host-visible buffers:
//   1. WorldProbeClear.comp.slang  — every hash slot becomes empty, counters 0
//   2. WorldProbe.comp.slang       — one thread per pixel of the final lit image
//
// The probe is a ground-plane measurement: a pixel is reprojected through the
// inverse view-projection of the *recording* camera and quantised to a voxel.
// Pixels above WORLDPROBE_Y_MAX are dropped, so what lands in the table is the
// walkable ground and nothing else.
//
// Luminance is summed as fixed point (luminance * WORLDPROBE_LUM_SCALE). The
// order in which pixels reach a cell must not change the stored value: two runs
// of the same static scene have to produce bit-identical means, which a float
// atomicAdd cannot promise. Integer addition is commutative, so it can.
//
// Must be kept in sync with Render3D/WorldProbe/WorldProbeTypes.h on the CPU.
// ═══════════════════════════════════════════════════════════════════════════

struct WorldProbeSlot
{
    uint key;         // packed cell coordinate, WORLDPROBE_EMPTY_KEY = free
    uint count;       // pixels accumulated into this cell
    uint sumLumFixed; // sum of luminance * WORLDPROBE_LUM_SCALE (fixed point)
    uint minLumBits;  // ordered-uint encoding of the minimum luminance
    uint maxLumBits;  // ordered-uint encoding of the maximum luminance
    uint _pad;
};

struct WorldProbePushConstants
{
    float4x4 invViewProjection;
    float4   originVoxelSize; // xyz = grid origin (metres), w = voxel size (metres)
    uint4    params;          // x = tableMask, y = reverseY, z = frameIndex, w = width | height << 16
    int4     cellBounds;      // x = minCellX, y = maxCellX, z = minCellZ, w = maxCellZ
};

struct WorldProbeClearPushConstants
{
    uint slotCount;
    uint _pad0;
    uint _pad1;
    uint _pad2;
};

// Statistics buffer layout (uints).
static const uint WORLDPROBE_STAT_ACCEPTED_COUNT   = 0;
static const uint WORLDPROBE_STAT_ACCEPTED_MIN_Y   = 1;
static const uint WORLDPROBE_STAT_ACCEPTED_MAX_Y   = 2;
static const uint WORLDPROBE_STAT_ACCEPTED_SUM_Y   = 3;
static const uint WORLDPROBE_STAT_VALID_COUNT      = 4;
static const uint WORLDPROBE_STAT_VALID_MIN_Y      = 5;
static const uint WORLDPROBE_STAT_VALID_MAX_Y      = 6;
static const uint WORLDPROBE_STAT_VALID_SUM_Y      = 7;
static const uint WORLDPROBE_STAT_INSERT_FAILURES  = 8;
static const uint WORLDPROBE_STAT_TOUCHED_OVERFLOW = 9;
static const uint WORLDPROBE_STAT_GROUND_BAND      = 10;
static const uint WORLDPROBE_STAT_ABOVE_GROUND     = 11;
static const uint WORLDPROBE_STAT_COUNT            = 12;

static const uint  WORLDPROBE_EMPTY_KEY  = 0xFFFFFFFFu;
static const float WORLDPROBE_LUM_SCALE  = 100000.0f;
// The vertical diagnostic is accumulated as int32 fixed point. 1 mm resolution
// with the accumulated value clamped to +/-0.4 m keeps a full-screen sum inside
// 32 bits, and the exact per-pixel range is reported through the ordered
// min/max bits next to it.
static const float WORLDPROBE_Y_SUM_SCALE   = 1000.0f;
static const float WORLDPROBE_Y_SUM_CLAMP_M = 0.4f;
// The band the acceptance is stated in: a ground pixel must reconstruct within
// two centimetres of y = 0.
static const float WORLDPROBE_GROUND_BAND_M = 0.02f;
// "Ground level" in world metres. The task's acceptance target is a ground
// plane at y = 0, so only pixels at or below this height are kept.
static const float WORLDPROBE_Y_MAX = 0.05f;
static const float WORLDPROBE_Y_MIN = -2.0f;
static const uint  WORLDPROBE_MAX_PROBES = 64u;
static const int   WORLDPROBE_CELL_Y_ORIGIN = 8;
static const int   WORLDPROBE_CELL_XZ_LIMIT = 8192;

// Exact cell coordinate -> key. The key IS the coordinate (packed), so a
// matched key never needs a second coordinate comparison and the CPU can unpack
// the cell without any side table.
inline uint worldProbePackKey(int3 cell)
{
    uint x = uint(cell.x + WORLDPROBE_CELL_XZ_LIMIT) & 0x3FFFu;
    uint z = uint(cell.z + WORLDPROBE_CELL_XZ_LIMIT) & 0x3FFFu;
    uint y = uint(cell.y + WORLDPROBE_CELL_Y_ORIGIN) & 0xFu;
    return x | (z << 14u) | (y << 28u);
}

// Monotonic float -> uint mapping: comparing the encoded values as uints gives
// the same order as comparing the floats, so InterlockedMin/Max on the encoding
// is a float min/max without needing float atomics.
inline uint worldProbeOrderFloat(float v)
{
    uint bits = asuint(v);
    return (bits & 0x80000000u) != 0u ? ~bits : (bits | 0x80000000u);
}

inline float worldProbeUnorderFloat(uint encoded)
{
    uint bits = (encoded & 0x80000000u) != 0u ? (encoded & 0x7FFFFFFFu) : ~encoded;
    return asfloat(bits);
}

inline uint worldProbeHash(uint key)
{
    // A cheap 32-bit avalanche; the probe relies on it only for dispersion.
    key ^= key >> 16u;
    key *= 0x7FEB352Du;
    key ^= key >> 15u;
    key *= 0x846CA68Bu;
    key ^= key >> 16u;
    return key;
}
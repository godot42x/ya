#include "Common/Helper.slang"
#include "WorldProbe/WorldProbeCommon.slang"

// ═══════════════════════════════════════════════════════════════════════════
// World-space voxel probe — one thread per pixel of the final lit image.
//
// Dispatch: (ceil(width / 8), ceil(height / 8), 1)
//
// This reads the frame AFTER the lighting stage wrote it (deferred lit colour,
// linear HDR) and the depth the rasteriser wrote with the same projection, so
// the measurement is of the image the player sees, not of any shadow-pass
// intermediate state.
// ═══════════════════════════════════════════════════════════════════════════

[[vk::binding(0, 0)]] Sampler2D                     uDepth;
[[vk::binding(1, 0)]] Sampler2D                     uLitColor;
[[vk::binding(2, 0)]] RWStructuredBuffer<WorldProbeSlot> uTable;
[[vk::binding(3, 0)]] RWStructuredBuffer<uint>      uTouched;
[[vk::binding(4, 0)]] RWStructuredBuffer<uint>      uCellCount;
[[vk::binding(5, 0)]] RWStructuredBuffer<uint>      uStats;

[[vk::push_constant]] ConstantBuffer<WorldProbePushConstants, Std140DataLayout> pc;

// The full-screen passes of this tree take uv from the clip position with no
// y flip, and flip the uv they hand to the projection when the viewport is
// reversed (see SSAO.slang). The depth buffer is written through that same
// reversed viewport, so the reconstruction has to apply the same flip or the
// reprojected point lands mirrored in the world.
inline float2 worldProbeClipUV(float2 uv)
{
    float2 clipUV = uv;
    if (pc.params.y != 0u) {
        clipUV.y = 1.0f - clipUV.y;
    }
    return clipUV;
}

inline void worldProbeAccumulate(uint key, float lum, uint tableMask, uint touchedCapacity)
{
    uint slot = worldProbeHash(key) & tableMask;

    for (uint probe = 0u; probe < WORLDPROBE_MAX_PROBES; ++probe) {
        uint index = (slot + probe) & tableMask;
        uint existing = uTable[index].key;

        if (existing == WORLDPROBE_EMPTY_KEY) {
            // Exactly one thread publishes the key; the clear pass already left
            // the payload at its empty value, so a thread that arrives after
            // the publication can add into it immediately.
            uint previous = WORLDPROBE_EMPTY_KEY;
            InterlockedCompareExchange(uTable[index].key, WORLDPROBE_EMPTY_KEY, key, previous);
            if (previous == WORLDPROBE_EMPTY_KEY) {
                uint touchedIndex = 0u;
                InterlockedAdd(uCellCount[0], 1u, touchedIndex);
                if (touchedIndex < touchedCapacity) {
                    uTouched[touchedIndex] = index;
                }
                else {
                    InterlockedAdd(uStats[WORLDPROBE_STAT_TOUCHED_OVERFLOW], 1u);
                }
                existing = key;
            }
            else {
                existing = previous;
            }
        }

        if (existing == key) {
            InterlockedAdd(uTable[index].count, 1u);
            InterlockedAdd(uTable[index].sumLumFixed, uint(max(lum, 0.0f) * WORLDPROBE_LUM_SCALE));

            // The ordered encoding makes unsigned min/max the float min/max.
            uint lumBits = worldProbeOrderFloat(lum);
            InterlockedMin(uTable[index].minLumBits, lumBits);
            InterlockedMax(uTable[index].maxLumBits, lumBits);
            return;
        }
    }

    // The table is sized from the grid extent, so this only happens if the
    // occupancy assumption was wrong; counted so the CPU run can say so.
    InterlockedAdd(uStats[WORLDPROBE_STAT_INSERT_FAILURES], 1u);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void compMain(uint3 tid : SV_DispatchThreadID)
{
    const uint width  = pc.params.w & 0xFFFFu;
    const uint height = (pc.params.w >> 16u) & 0xFFFFu;
    if (tid.x >= width || tid.y >= height) {
        return;
    }

    const float2 resolution = float2(float(width), float(height));
    const float2 uv         = (float2(tid.xy) + 0.5f) / resolution;

    float depth = uDepth.SampleLevel(uv, 0.0f).r;
    if (depth >= 0.999999f) {
        return; // sky / no geometry: there is no world position to probe.
    }

    float3 color = uLitColor.SampleLevel(uv, 0.0f).rgb;
    float  lum   = dot(color, float3(0.2126f, 0.7152f, 0.0722f));

    float2 clipUV = worldProbeClipUV(uv);
    float2 ndcXY  = clipUV * 2.0f - 1.0f;
    float4 world  = mul(pc.invViewProjection, float4(ndcXY, depth, 1.0f));
    if (abs(world.w) < 1e-6f) {
        return;
    }
    float3 worldPos = world.xyz / world.w;

    // Diagnostics over EVERY pixel with geometry, before any filter. This is what
    // proves the depth/matrix convention: on a ground plane the share of pixels
    // that reconstruct inside the ground band has to be near one, and a broken
    // convention sends essentially all of them elsewhere. The plain minimum is
    // not a usable criterion on its own -- vertical geometry (a box side) always
    // contributes pixels at every height, so the band share is the statistic that
    // can tell a correct reprojection from a wrong one.
    float yFixed = clamp(worldPos.y, -WORLDPROBE_Y_SUM_CLAMP_M, WORLDPROBE_Y_SUM_CLAMP_M) * WORLDPROBE_Y_SUM_SCALE;
    uint  yBits  = worldProbeOrderFloat(worldPos.y);
    InterlockedAdd(uStats[WORLDPROBE_STAT_VALID_COUNT], 1u);
    InterlockedAdd(uStats[WORLDPROBE_STAT_VALID_SUM_Y], uint(int(yFixed)));
    InterlockedMin(uStats[WORLDPROBE_STAT_VALID_MIN_Y], yBits);
    InterlockedMax(uStats[WORLDPROBE_STAT_VALID_MAX_Y], yBits);
    if (worldPos.y >= -WORLDPROBE_GROUND_BAND_M && worldPos.y <= WORLDPROBE_GROUND_BAND_M) {
        InterlockedAdd(uStats[WORLDPROBE_STAT_GROUND_BAND], 1u);
    }
    else if (worldPos.y > WORLDPROBE_GROUND_BAND_M) {
        InterlockedAdd(uStats[WORLDPROBE_STAT_ABOVE_GROUND], 1u);
    }

    if (worldPos.y > WORLDPROBE_Y_MAX || worldPos.y < WORLDPROBE_Y_MIN) {
        return; // above the ground (or far below it): not this probe's subject.
    }

    const float voxelSize = pc.originVoxelSize.w;
    const float3 origin   = pc.originVoxelSize.xyz;
    int3 cell = int3(floor((worldPos - origin) / voxelSize));

    // Crop to the configured grid. A voxel probe is about a patch of ground, not
    // about every metre the camera can see; without the crop a 600 m ground
    // plane would spread the same table over useless distance.
    if (cell.x < pc.cellBounds.x || cell.x > pc.cellBounds.y ||
        cell.z < pc.cellBounds.z || cell.z > pc.cellBounds.w) {
        return;
    }

    // "Accepted" means "entered the grid", not "was at ground level somewhere in
    // the frame": a distant ground pixel at a grazing angle reconstructs with
    // centimetres of vertical error, and it is exactly the pixel the grid crop
    // exists to drop. The vertical range reported here is the range of the points
    // the probe actually measures.
    InterlockedAdd(uStats[WORLDPROBE_STAT_ACCEPTED_COUNT], 1u);
    InterlockedAdd(uStats[WORLDPROBE_STAT_ACCEPTED_SUM_Y], uint(int(yFixed)));
    InterlockedMin(uStats[WORLDPROBE_STAT_ACCEPTED_MIN_Y], yBits);
    InterlockedMax(uStats[WORLDPROBE_STAT_ACCEPTED_MAX_Y], yBits);
    cell = clamp(cell,
                 int3(-WORLDPROBE_CELL_XZ_LIMIT, -WORLDPROBE_CELL_Y_ORIGIN, -WORLDPROBE_CELL_XZ_LIMIT),
                 int3(WORLDPROBE_CELL_XZ_LIMIT - 1, 15 - WORLDPROBE_CELL_Y_ORIGIN, WORLDPROBE_CELL_XZ_LIMIT - 1));

    uint key = worldProbePackKey(cell);
    if (key == WORLDPROBE_EMPTY_KEY) {
        return;
    }

    worldProbeAccumulate(key, lum, pc.params.x, pc.params.x + 1u);
}
#include "Common/Helper.slang"
#include "WorldProbe/WorldProbeCommon.slang"

// ═══════════════════════════════════════════════════════════════════════════
// World-space voxel probe — reset the hash table and the counters.
//
// Dispatch: (ceil(slotCount / 64), 1, 1)
//
// Every slot starts empty with a zeroed payload. Pre-initialising the payload
// (instead of initialising it when a slot is claimed) is what lets the claim be
// a single atomic key publication: a thread that arrives right after the
// publication already sees valid zero counters to add into.
// ═══════════════════════════════════════════════════════════════════════════

// Bindings are shared with WorldProbe.comp.slang (and with its descriptor set
// layout): the clear pass changes the table, the counter and the statistics, and
// nothing else.
[[vk::binding(2, 0)]] RWStructuredBuffer<WorldProbeSlot> uTable;
[[vk::binding(4, 0)]] RWStructuredBuffer<uint>      uCellCount;
[[vk::binding(5, 0)]] RWStructuredBuffer<uint>      uStats;

[[vk::push_constant]] ConstantBuffer<WorldProbeClearPushConstants, Std140DataLayout> pc;

[shader("compute")]
[numthreads(64, 1, 1)]
void compMain(uint3 tid : SV_DispatchThreadID)
{
    if (tid.x < pc.slotCount) {
        WorldProbeSlot empty;
        empty.key         = WORLDPROBE_EMPTY_KEY;
        empty.count       = 0u;
        empty.sumLumFixed = 0u;
        empty.minLumBits  = 0xFFFFFFFFu;
        empty.maxLumBits  = 0u;
        empty._pad        = 0u;
        uTable[tid.x] = empty;
    }

    if (tid.x == 0u) {
        uCellCount[0] = 0u;
        for (uint stat = 0u; stat < WORLDPROBE_STAT_COUNT; ++stat) {
            uStats[stat] = (stat == WORLDPROBE_STAT_ACCEPTED_MIN_Y ||
                            stat == WORLDPROBE_STAT_VALID_MIN_Y)
                               ? 0xFFFFFFFFu
                               : 0u;
        }
    }
}
#pragma once

#include <cstdint>

namespace ya
{

/// `render.worldProbe.*` of the runtime config document.
///
/// The probe is off unless the document says otherwise: it allocates device and
/// host memory and inserts two dispatches into the frame, so a game path that
/// never asked for it must pay nothing.
///
/// The grid is centred on (originX, originZ): a probe is placed over the patch of
/// ground someone wants to measure, and the cells around that point get negative
/// indices on the low side, exactly as the exported `cell` values show.
struct WorldProbeSettings
{
    bool  bEnabled = false;
    /// Edge length of one probe voxel, in millimetres -- the unit the config and
    /// the export both speak, kept verbatim so `voxels.json` reports what was
    /// asked for and not a float round-trip of it.
    float voxelSizeMm = 100.0f;
    /// Centre of the probed ground patch; y is always 0 (the probe is a ground probe).
    float originX         = 0.0f;
    float originZ         = 0.0f;
    float extentX         = 20.0f;
    float extentZ         = 20.0f;

    [[nodiscard]] float   voxelSizeMeters() const { return voxelSizeMm * 0.001f; }
    [[nodiscard]] int32_t cellCountX() const;
    [[nodiscard]] int32_t cellCountZ() const;
    [[nodiscard]] int32_t cellMinX() const;
    [[nodiscard]] int32_t cellMaxX() const;
    [[nodiscard]] int32_t cellMinZ() const;
    [[nodiscard]] int32_t cellMaxZ() const;
    /// Hash table capacity: a power of two at least three times the ground
    /// footprint, so the linear probing stays well inside a sane load factor.
    [[nodiscard]] uint32_t tableSlotCount() const;

    /// Reads ConfigManager's `runtime` document. Never writes it.
    [[nodiscard]] static WorldProbeSettings fromConfig();
};

} // namespace ya
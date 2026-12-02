#pragma once

#include <array>
#include <cstdint>

namespace ya
{

/// How many entity ids a debug-normal selection can carry. A hierarchy
/// selection (a model root) expands to its mesh entities, so the set is a list
/// rather than one id: the pass draws exactly the meshes the editor resolved,
/// and the resolution happens in the editor once per selection change.
inline constexpr uint32_t kMaxDebugNormalSelectedEntities = 64;

/// Switches for the GPU vertex-normal view.
///
/// The values travel from |DebugPrimitives::SettingsSnapshot| through
/// |DebugRenderSystem::buildNormalSettings|. `bEnabled == false` means a render
/// pipeline never adds the pass, so an off frame records exactly the passes it
/// recorded before the feature existed.
struct DebugNormalSettings
{
    bool     bEnabled      = false;
    bool     bDrawStatic   = true;
    bool     bDrawSkinned  = true;
    bool     bDepthTest    = true;
    bool     bOnlySelected = true;
    /// Empty selection + `bOnlySelected` draws nothing; the editor's view option
    /// means "the selected entity", so an empty selection is an empty view.
    std::array<uint32_t, kMaxDebugNormalSelectedEntities> selectedEntities{};
    uint32_t selectedEntityCount = 0;
    uint32_t maxMeshes           = 64;  // draw-call cap for the debug view
    float    lineLengthScale     = 0.05f;
    bool     bColorByNormal      = true;

    [[nodiscard]] bool isSelected(uint32_t entityId) const
    {
        for (uint32_t index = 0; index < selectedEntityCount; ++index) {
            if (selectedEntities[index] == entityId) {
                return true;
            }
        }
        return false;
    }
};

} // namespace ya

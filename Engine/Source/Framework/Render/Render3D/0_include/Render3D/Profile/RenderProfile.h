#pragma once
#include "Core/Base.h"

#include <cstdint>
#include <string_view>

#include "Render2D/TextureTableBatch.h"
#include "Render3D/Common/RenderPipelineSettings.h"

namespace ya
{

/// A named capability bundle. Tiers are baked together: one binary carries every row below and
/// the runtime picks one by name, so switching a tier never asks for a second build.
enum class ERenderTier : uint8_t
{
    Frontier   = 0,
    Compatible = 1,
};

struct RenderProfile
{
    ERenderTier tier = ERenderTier::Frontier;
    const char* name = "frontier";
    /// A requirement, not a choice: this tier's passes are built on base-vertex draws. Selecting
    /// it on a device without them is refused at startup by name -- silently folding the base into
    /// every index instead would be a different pipeline wearing this tier's name.
    bool requiresBaseVertexDraw = false;
    /// The pipeline this tier starts on: the pass set it runs is the one this kind builds, so the
    /// table names the kind instead of keeping a second copy of the pass list. The device still gets
    /// the last word -- see deviceCanRunPipeline.
    ERenderPipelineKind pipeline = ERenderPipelineKind::Forward;

    /// The device half of the question. A backend without compute lists or SSBOs cannot run the
    /// deferred path; the forward path needs neither.
    [[nodiscard]] constexpr bool deviceCanRunPipeline(bool bComputeShader, bool bStorageBuffer) const
    {
        return pipeline == ERenderPipelineKind::Forward || (bComputeShader && bStorageBuffer);
    }

    [[nodiscard]] constexpr EScreenIndexStrategy screenIndexStrategy() const
    {
        return requiresBaseVertexDraw ? EScreenIndexStrategy::DeviceDefault
                                      : EScreenIndexStrategy::FoldBaseIntoIndices;
    }
};

/// Every baked tier, in table order.
[[nodiscard]] YA_RENDER_3D_API const RenderProfile* renderProfiles();
[[nodiscard]] YA_RENDER_3D_API size_t renderProfileCount();

/// Picks the row this process runs. Unknown names are refused by name; nothing silently falls
/// back, because a typo would then look like a tier that behaves like the default.
[[nodiscard]] YA_RENDER_3D_API bool selectRenderTier(std::string_view name);

[[nodiscard]] YA_RENDER_3D_API const RenderProfile& currentRenderProfile();
[[nodiscard]] YA_RENDER_3D_API std::string_view currentRenderTierName();

/// Checks the selected tier against the device it is about to run on. Returns an empty string when
/// it holds, else the refusal to print: a tier names what it needs, so a device that cannot back it
/// is a startup error rather than a slower path.
[[nodiscard]] YA_RENDER_3D_API std::string_view renderTierRefusal(bool bDeviceBaseVertexDraw);

} // namespace ya

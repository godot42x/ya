#include "Render3D/Profile/RenderProfile.h"

namespace ya
{

namespace
{

/// One row per tier, all of them baked into every build.
constexpr RenderProfile kProfiles[] = {
    // The Vulkan pipeline: deferred shading, compute light lists, base-vertex draws.
    RenderProfile{.tier              = ERenderTier::Frontier,
                  .name              = "frontier",
                  .requiresBaseVertexDraw = true,
                  .pipeline          = ERenderPipelineKind::Deferred},
    // The portable pipeline: the subset a GL 3.2-class device can actually run.
    RenderProfile{.tier              = ERenderTier::Compatible,
                  .name              = "compatible",
                  .requiresBaseVertexDraw = false,
                  .pipeline          = ERenderPipelineKind::Forward},
};

const RenderProfile* g_selected = &kProfiles[0];

} // namespace

const RenderProfile* renderProfiles()
{
    return kProfiles;
}

size_t renderProfileCount()
{
    return sizeof(kProfiles) / sizeof(kProfiles[0]);
}

bool selectRenderTier(std::string_view name)
{
    for (const RenderProfile& profile : kProfiles) {
        if (name == profile.name) {
            g_selected = &profile;
            return true;
        }
    }
    return false;
}

const RenderProfile& currentRenderProfile()
{
    return *g_selected;
}

std::string_view currentRenderTierName()
{
    return g_selected->name;
}

std::string_view renderTierRefusal(bool bDeviceBaseVertexDraw)
{
    if (g_selected->requiresBaseVertexDraw && !bDeviceBaseVertexDraw) {
        return "this device cannot draw with a base vertex, which the selected tier is built on";
    }
    return {};
}

} // namespace ya

#include "Render3D/Profile/RenderProfile.h"

namespace ya
{

namespace
{

/// One row per tier, all of them baked into every build. A field here decides what that tier
/// exists as; nothing downstream re-decides it.
constexpr RenderProfile kProfiles[] = {
    RenderProfile{.tier = ERenderTier::Frontier,
                  .name = "frontier",
                  .indexEncoding = EIndexEncoding::Uniform32,
                  .indexWidthBits = 32},
    RenderProfile{.tier = ERenderTier::Compatible,
                  .name = "compatible",
                  .indexEncoding = EIndexEncoding::RebaseOffset,
                  .indexWidthBits = 16},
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

} // namespace ya
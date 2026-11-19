#include "Render3D/ScreenSpace/ScreenSpaceEffect.h"

namespace ya
{

void ScreenSpaceEffectRegistry::add(IScreenSpaceEffect* effect)
{
    if (effect == nullptr) {
        return;
    }
    _effects.push_back(effect);
}

void ScreenSpaceEffectRegistry::clear()
{
    _effects.clear();
}

RGTextureHandle ScreenSpaceEffectRegistry::applyAfterLighting(ScreenSpaceEffectContext& ctx,
                                                              RGTextureHandle           colorStream)
{
    ctx.color = colorStream;
    for (IScreenSpaceEffect* effect : _effects) {
        if (effect == nullptr || effect->point() != EScreenSpacePoint::AfterLighting || !effect->isEnabled()) {
            // A disabled effect is not run at all -- it is not run "into doing
            // nothing", so it appends no graph pass either.
            continue;
        }
        if (auto replaced = effect->appendGraphPasses(ctx)) {
            colorStream = *replaced;
            ctx.color   = colorStream;
        }
    }
    return colorStream;
}

} // namespace ya

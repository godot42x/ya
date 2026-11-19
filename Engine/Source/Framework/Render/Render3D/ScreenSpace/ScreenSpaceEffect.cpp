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

RGTextureHandle ScreenSpaceEffectRegistry::apply(EScreenSpacePoint         point,
                                                 ScreenSpaceEffectContext& ctx,
                                                 RGTextureHandle           colorStream)
{
    ctx.color = colorStream;
    for (IScreenSpaceEffect* effect : _effects) {
        if (effect == nullptr || effect->point() != point || !effect->isEnabled()) {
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

RGTextureHandle ScreenSpaceEffectRegistry::applyAfterLighting(ScreenSpaceEffectContext& ctx,
                                                              RGTextureHandle           colorStream)
{
    return apply(EScreenSpacePoint::AfterLighting, ctx, colorStream);
}

RGTextureHandle ScreenSpaceEffectRegistry::applyBeforeBloom(ScreenSpaceEffectContext& ctx,
                                                           RGTextureHandle           colorStream)
{
    return apply(EScreenSpacePoint::BeforeBloom, ctx, colorStream);
}

} // namespace ya
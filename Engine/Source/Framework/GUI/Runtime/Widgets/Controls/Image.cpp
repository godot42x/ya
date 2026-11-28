#include "GUI/Widgets/Controls/Image.h"

#include "GUI/Widgets/UIFrameSnapshot.h"
#include "RHI/Core/Texture.h"


namespace ya
{

void UIImage::setTexture(std::shared_ptr<Texture> texture)
{
    if (_texture == texture) {
        return;
    }
    // Reading the extent asks the texture: only a fit-width image needs that answer, and only
    // such an image is guaranteed a real texture. Callers that stash a asset placeholder (a
    // non-null stand-in for "something is bound") must not be dereferenced here.
    const glm::vec2 before = _bFitWidth ? textureExtent() : glm::vec2(0.0f);
    _texture               = std::move(texture);
    invalidateProperty(EUIPropertyImpact::Paint);
    if (!_bFitWidth) {
        return;
    }

    // A fit-width image is as tall as its texture's ratio, so a texture of another size
    // (a live RT that was just reallocated) changes the height: the row it sits in has
    // to be measured again, or the stale height stays until something else dirties it.
    const glm::vec2 after = textureExtent();
    if (before.x != after.x || before.y != after.y) {
        invalidateProperty(EUIPropertyImpact::Layout);
    }
}

void UIImage::setResourceMissing(bool missing)
{
    if (_bResourceMissing == missing) {
        return;
    }
    _bResourceMissing = missing;
    invalidateProperty(EUIPropertyImpact::Paint);
}

void UIImage::setOpaqueSample(bool opaque)
{
    if (_bOpaqueSample == opaque) {
        return;
    }
    _bOpaqueSample = opaque;
    invalidateProperty(EUIPropertyImpact::Paint);
}

void UIImage::setScaleMode(EImageScaleMode mode)
{
    if (_scaleMode == mode) {
        return;
    }
    _scaleMode = mode;
    invalidateProperty(EUIPropertyImpact::Paint);
}

void UIImage::setFitWidth(bool fit)
{
    if (_bFitWidth == fit) {
        return;
    }
    _bFitWidth = fit;
    // The height is now a function of the width this image is given, so a new width has
    // to reach a re-measure; a paint-only invalidation would keep the old height.
    invalidateProperty(EUIPropertyImpact::Layout);
}

glm::vec2 UIImage::textureExtent() const
{
    if (!_texture) {
        return glm::vec2(0.0f);
    }
    return {static_cast<float>(_texture->getWidth()), static_cast<float>(_texture->getHeight())};
}

glm::vec2 UIImage::computeDesiredSizeForWidth(float availableWidth) const
{
    const glm::vec2 extent = _bFitWidth ? textureExtent() : glm::vec2(0.0f);
    if (extent.x <= 0.0f || extent.y <= 0.0f) {
        return UIElement::computeDesiredSizeForWidth(availableWidth);
    }
    const float width = std::max(0.0f, availableWidth);
    return {width, width * extent.y / extent.x};
}

glm::vec2 UIImage::computeIntrinsicSize() const
{
    const glm::vec2 extent = _bFitWidth ? textureExtent() : glm::vec2(0.0f);
    if (extent.x <= 0.0f || extent.y <= 0.0f) {
        return UIElement::computeIntrinsicSize();
    }
    // No width to fit yet: one height unit of the texture's own ratio. A pixel size here
    // would make an unconstrained fit-width image a thousand points tall.
    return {extent.x / extent.y, 1.0f};
}

namespace
{

Rect2D spriteDestRect(const Rect2D& bounds, EImageScaleMode mode, const Texture& texture)
{
    if (mode != EImageScaleMode::Contain) {
        return bounds;
    }
    return containedImageRect(bounds,
                              static_cast<float>(texture.getWidth()),
                              static_cast<float>(texture.getHeight()));
}

} // namespace

void UIImage::paintSelf(UIFrameBuilder& builder)
{
    if (_texture) {
        builder.addSprite(spriteDestRect(_layoutRect, _scaleMode, *_texture),
                          _tint,
                          _texture,
                          {0.0f, 0.0f},
                          {1.0f, 1.0f},
                          _bOpaqueSample);
        return;
    }

    const FImageStyle& style = resolvedStyle();
    if (!_assetPath.empty()) {
        const FGuiTextureLookup lookup = builder.resolveTextureLookup(_assetPath);
        if (lookup.state == EGuiTextureState::Ready && lookup.texture) {
            builder.addSprite(spriteDestRect(_layoutRect, _scaleMode, *lookup.texture),
                              _tint,
                              lookup.texture);
            return;
        }
        if (lookup.state == EGuiTextureState::Failed || _bResourceMissing) {
            builder.addBrush(_layoutRect, style.errorFill);
            return;
        }
        builder.addBrush(_layoutRect, style.placeholderFill);
        return;
    }

    builder.addBrush(_layoutRect, _bResourceMissing ? style.errorFill : style.placeholderFill);
}

} // namespace ya

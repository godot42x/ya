#include "OpenGLRenderResourceFactory.h"

#include "OpenGLBuffer.h"
#include "OpenGLFormat.h"
#include "OpenGLSampler.h"

#include "Core/Log.h"

namespace ya
{

OpenGLImageView::OpenGLImageView(std::shared_ptr<OpenGLImage> image, const ImageViewCreateInfo& ci)
    : _owner(std::move(image))
    , _desc(ci)
{
    _image            = _owner.get();
    _subresourceRange = ImageSubresourceRange{.aspectMask     = _desc.aspectFlags,
                                              .baseMipLevel  = _desc.baseMipLevel,
                                              .levelCount    = _desc.levelCount,
                                              .baseArrayLayer = _desc.baseArrayLayer,
                                              .layerCount    = _desc.layerCount};
}

ImageViewHandle OpenGLImageView::getHandle() const
{
    // GL has no view object to name: the texture name plus this range IS the
    // view, and the sink reads both when it binds. Returning the texture name
    // would make two ranges of one image indistinguishable to any caller that
    // keys on the handle, so the wrapper's own address is the identity.
    return ImageViewHandle(reinterpret_cast<void*>(static_cast<uintptr_t>(
        reinterpret_cast<uintptr_t>(static_cast<const void*>(this)))));
}

EFormat::T OpenGLImageView::getFormat() const
{
    return _owner != nullptr ? _owner->getFormat() : EFormat::Undefined;
}

void OpenGLImageView::setDebugName(const std::string& name)
{
    _desc.label = name;
}

std::shared_ptr<IBuffer> OpenGLRenderResourceFactory::createBuffer(const BufferCreateInfo& desc)
{
    auto buffer = std::make_shared<OpenGLBuffer>(desc);
    if (!buffer->isValid()) {
        return nullptr;
    }
    return buffer;
}

std::shared_ptr<Sampler> OpenGLRenderResourceFactory::createSampler(const SamplerDesc& desc)
{
    auto sampler = std::make_shared<OpenGLSampler>(desc);
    if (!sampler->isValid()) {
        return nullptr;
    }
    return sampler;
}

std::shared_ptr<IImage> OpenGLRenderResourceFactory::createImage(const ImageCreateInfo& desc)
{
    auto image = std::make_shared<OpenGLImage>(desc);
    if (!image->isValid()) {
        return nullptr;
    }
    return image;
}

std::shared_ptr<IImage> OpenGLRenderResourceFactory::importImage(const ImportedImageDesc& desc)
{
    auto image = std::make_shared<OpenGLImage>(desc);
    if (!image->isValid()) {
        return nullptr;
    }
    return image;
}

std::shared_ptr<IImageView> OpenGLRenderResourceFactory::createImageView(
    std::shared_ptr<IImage> image, const ImageViewCreateInfo& desc)
{
    auto glImage = std::dynamic_pointer_cast<OpenGLImage>(image);
    if (glImage == nullptr) {
        YA_CORE_ERROR("OpenGLRenderResourceFactory::createImageView('{}'): image is not an "
                      "OpenGLImage",
                      desc.label);
        return nullptr;
    }

    // GL fixes the texture target at creation, and a sampler's type comes from its declaration, so a
    // View2DArray over anything but array storage would sample through a mismatched target -- the
    // one-layer page is exactly the case where the layer count no longer reveals the mistake.
    if (desc.viewType == EImageViewType::View2DArray &&
        glImage->glTarget() != GL_TEXTURE_2D_ARRAY &&
        glImage->glTarget() != GL_TEXTURE_CUBE_MAP_ARRAY) {
        YA_CORE_ERROR("OpenGLRenderResourceFactory::createImageView('{}'): a 2D array view needs "
                      "array storage, but the image target is 0x{:x}",
                      desc.label, glImage->glTarget());
        return nullptr;
    }

    // Refuse a range the storage does not have instead of producing a view
    // whose every use fails later with GL_INVALID_VALUE.
    if (desc.levelCount == 0 || desc.layerCount == 0 ||
        desc.baseMipLevel + desc.levelCount > glImage->getMipLevels() ||
        desc.baseArrayLayer + desc.layerCount > glImage->getArrayLayers()) {
        YA_CORE_ERROR("OpenGLRenderResourceFactory::createImageView('{}'): mip/layer range "
                      "({}+{} of {}, {}+{} of {}) is outside the image",
                      desc.label, desc.baseMipLevel, desc.levelCount, glImage->getMipLevels(),
                      desc.baseArrayLayer, desc.layerCount, glImage->getArrayLayers());
        return nullptr;
    }
    // None means "the whole image": GL has no aspect to be wrong about, so it
    // derives from the format. A stated aspect must agree with the storage.
    if ((desc.aspectFlags & EImageAspect::Color) != 0 || (desc.aspectFlags & EImageAspect::Depth) != 0) {
        const bool bWantsDepth = (desc.aspectFlags & EImageAspect::Depth) != 0;
        if (bWantsDepth != glFormatIsDepth(glImage->getFormat())) {
            YA_CORE_ERROR("OpenGLRenderResourceFactory::createImageView('{}'): aspect 0x{:x} does "
                          "not match format {}",
                          desc.label, static_cast<uint32_t>(desc.aspectFlags),
                          static_cast<int>(glImage->getFormat()));
            return nullptr;
        }
    }

    return std::make_shared<OpenGLImageView>(std::move(glImage), desc);
}

} // namespace ya

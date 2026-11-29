#pragma once

#include "OpenGLImage.h"

#include "RHI/Core/RenderResourceFactory.h"

#include "glad/glad.h"

#include <memory>
#include <string>

namespace ya
{

/// A subresource projection of an OpenGLImage.
///
/// GL refuses to bind a subresource you did not name: a mip level range and a
/// layer range are arguments of the sampling or attachment call, not properties
/// of a separate view object. So this carries the range and the owning image;
/// the sink reads both when it binds.
struct OpenGLImageView final : public IImageView
{
  public:
    OpenGLImageView(std::shared_ptr<OpenGLImage> image, const ImageViewCreateInfo& ci);

    [[nodiscard]] ImageViewHandle getHandle() const override;
    [[nodiscard]] EFormat::T      getFormat() const override;
    void                          setDebugName(const std::string& name) override;

    [[nodiscard]] const OpenGLImage*                  image() const { return _owner.get(); }
    [[nodiscard]] const std::shared_ptr<OpenGLImage>& imageShared() const { return _owner; }
    [[nodiscard]] const ImageViewCreateInfo&          desc() const { return _desc; }

  private:
    std::shared_ptr<OpenGLImage> _owner;
    ImageViewCreateInfo          _desc;
};

/// The GL answer to IRenderResourceFactory.
///
/// Every resource is created on the current context, and GL has exactly one.
/// The factory therefore holds no device: it names the resource types and the
/// device (see the presentation-surface step) is what guarantees a context is
/// current while they are built.
class OpenGLRenderResourceFactory final : public IRenderResourceFactory
{
  public:
    [[nodiscard]] std::shared_ptr<IBuffer>   createBuffer(const BufferCreateInfo& desc) override;
    [[nodiscard]] std::shared_ptr<Sampler>   createSampler(const SamplerDesc& desc) override;
    [[nodiscard]] std::shared_ptr<IImage>    createImage(const ImageCreateInfo& desc) override;
    [[nodiscard]] std::shared_ptr<IImage>    importImage(const ImportedImageDesc& desc) override;
    [[nodiscard]] std::shared_ptr<IImageView> createImageView(std::shared_ptr<IImage>    image,
                                                              const ImageViewCreateInfo& desc) override;
};

} // namespace ya

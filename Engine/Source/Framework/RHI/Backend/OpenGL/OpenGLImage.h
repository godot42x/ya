#pragma once

#include "RHI/Core/Image.h"
#include "RHI/Core/RenderResourceFactory.h"

#include "GLProc.h"

#include <string>

namespace ya
{

/// A GL texture.
///
/// In Vulkan an image and its view are separate objects with a layout state
/// machine attached to the image. In GL the texture IS the image: the storage
/// lives on it, the sampling state is a separate sampler object, and attaching
/// it to a framebuffer or sampling it never changes an "image layout". The view
/// (see OpenGLRenderResourceFactory) therefore only names a subresource range.
///
/// Color, depth and compressed storage all live here; the transfers into and out
/// of it belong to the command sink, which is the layer that can say "this is
/// the current context and these are the pixel-store rules".
struct OpenGLImage final : public IImage
{
  public:
    explicit OpenGLImage(const ImageCreateInfo& ci);
    /// Wrap a texture this backend did not allocate. The imported description
    /// says who owns the name: a borrowed one is never deleted here.
    explicit OpenGLImage(const ImportedImageDesc& desc);
    ~OpenGLImage() override;

    OpenGLImage(const OpenGLImage&)            = delete;
    OpenGLImage& operator=(const OpenGLImage&) = delete;

    // IImage
    [[nodiscard]] ImageHandle      getHandle() const override;
    [[nodiscard]] uint32_t         getWidth() const override { return _width; }
    [[nodiscard]] uint32_t         getHeight() const override { return _height; }
    [[nodiscard]] EFormat::T       getFormat() const override { return _format; }
    [[nodiscard]] uint32_t         getMipLevels() const override { return _mipLevels; }
    [[nodiscard]] uint32_t         getArrayLayers() const override { return _arrayLayers; }
    [[nodiscard]] EImageUsage::T   getUsage() const override { return _usage; }
    [[nodiscard]] EImageLayout::T  getCompatibilityLayout() const override { return _layout; }
    void                           setDebugName(const std::string& name) override { _label = name; }

    /// The RHI-facing layout mirror. GL has no per-image layout, so this is
    /// only what the RHI's tracker last said about the image (the sink updates
    /// it in the same pass that performs transitions), and it is never used to
    /// decide a GL call.
    void setCompatibilityLayout(EImageLayout::T layout) { _layout = layout; }

    [[nodiscard]] GLuint          glHandle() const { return _handle; }
    [[nodiscard]] GLenum          glTarget() const { return _target; }
    [[nodiscard]] bool            isValid() const { return _handle != 0; }
    [[nodiscard]] const std::string& label() const { return _label; }

  private:
    void createStorage(const ImageCreateInfo& ci);
    void wrapImported(const ImportedImageDesc& desc);

    GLuint             _handle      = 0;
    GLenum             _target      = GL_TEXTURE_2D;
    uint32_t           _width       = 0;
    uint32_t           _height      = 0;
    uint32_t           _depth       = 1;
    uint32_t           _mipLevels   = 1;
    uint32_t           _arrayLayers = 1;
    EFormat::T         _format      = EFormat::Undefined;
    EImageUsage::T     _usage       = EImageUsage::None;
    EGpuMemoryClass::T _memoryClass = EGpuMemoryClass::Auto;
    uint32_t           _samples     = 1;
    /// Storage this image registered in the backend's census; zero when it registered nothing
    /// (a wrapped import), so the destructor knows whether it has something to release.
    uint64_t           _byteSize    = 0;    EImageLayout::T    _layout      = EImageLayout::Undefined;
    bool               _owned       = true;
    std::string        _label;
};

} // namespace ya

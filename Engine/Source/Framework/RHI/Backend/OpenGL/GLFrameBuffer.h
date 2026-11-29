#pragma once

#include "RHI/Core/FrameBuffer.h"

#include "glad/glad.h"

namespace ya
{

struct GLRender;

/// A GL framebuffer object over images the caller owns.
///
/// Vulkan's frame buffer is created against a render pass and a set of
/// attachment views; the GL equivalent is an FBO name plus attachment points, and
/// that name is also what GLRenderPass binds. The attachments stay owned by the
/// caller, because the render graph owns the images.
///
/// Binding goes through the device's GLState rather than glBindFramebuffer: GL has
/// exactly one context, so an FBO bound behind the state's back leaves every later
/// bind believing a different one is current.
struct YA_RHI_BACKEND_API GLFrameBuffer final : public IFrameBuffer
{
  public:
    explicit GLFrameBuffer(GLRender& render);
    ~GLFrameBuffer() override;

    GLFrameBuffer(const GLFrameBuffer&)            = delete;
    GLFrameBuffer& operator=(const GLFrameBuffer&) = delete;

    // IFrameBuffer
    [[nodiscard]] Extent2D getExtent() const override { return _extent; }
    bool                   begin(CommandBuffer* commandBuffer) override;
    bool                   end(CommandBuffer* commandBuffer) override;
    bool                   onRecreate(const FrameBufferCreateInfo& ci) override;
    [[nodiscard]] void*    getHandle() const override { return reinterpret_cast<void*>(static_cast<uintptr_t>(_fbo)); }

    /// Framebuffer names this backend has created/deleted in this image. A test uses them
    /// to prove the device's cache reused a framebuffer (created did not move) and that
    /// nothing leaked (created == deleted once the device is gone). Diagnostics only.
    [[nodiscard]] static uint64_t createdCount();
    [[nodiscard]] static uint64_t deletedCount();

  private:
    void destroyFramebuffer();

    GLRender& _render;
    GLuint    _fbo                  = 0;
    Extent2D  _extent               = {};
    uint32_t  _colorAttachmentCount = 0;
};

} // namespace ya

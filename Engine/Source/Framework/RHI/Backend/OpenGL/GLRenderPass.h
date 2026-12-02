#pragma once

#include "RHI/Core/RenderPass.h"

#include "glad/glad.h"

#include <vector>

namespace ya
{

struct GLRender;
struct IFrameBuffer;

/// A GL render pass.
///
/// GL has no render-pass object: a pass is "which framebuffer is bound, what the
/// viewport is, and what got cleared". That is exactly what this object does, and
/// what IRenderPass's begin/end describe -- so the create info it carries is the
/// base class's _ci, not a second copy (a private copy would be the first thing to
/// drift).
///
/// Every GL call goes through the device's GLState: the framebuffer and the
/// viewport are single pieces of context state, and writing them behind the cache
/// would leave the next bind believing it is already current.
struct YA_RHI_BACKEND_API GLRenderPass final : public IRenderPass
{
  public:
    explicit GLRenderPass(GLRender& render);

    // IRenderPass
    bool                     recreate(const RenderPassCreateInfo& ci) override;
    void                     begin(CommandBuffer* commandBuffer, IFrameBuffer* framebuffer, const Extent2D& extent,
                                   const std::vector<ClearValue>& clearValues) override;
    void                     end(CommandBuffer* commandBuffer) override;
    [[nodiscard]] EFormat::T getDepthFormat() const override;
    /// The framebuffer name this pass currently has bound (0 = the window's
    /// default). GL has no render-pass object to hand out, so this is the
    /// bindable state a pass stands for.
    [[nodiscard]] void* getHandle() const override { return reinterpret_cast<void*>(static_cast<uintptr_t>(_currentFramebuffer)); }

  private:
    void clearAttachments(const std::vector<ClearValue>& clearValues);

    GLRender& _render;
    GLuint    _currentFramebuffer = 0;
};

} // namespace ya

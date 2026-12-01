#pragma once

#include "Core/Base.h"

#include "glad/glad.h"

#include <array>
#include <cstdint>

namespace ya
{

/// The device's single copy of the GL context state.
///
/// Vulkan can keep "which program is bound" in a command buffer because each
/// buffer records into its own scope. GL has exactly one context: two buffers
/// that each believed they had bound their own program would both be wrong
/// about the same state. So these caches belong to the DEVICE (one per
/// context), and the sink reads and writes them instead of carrying members of
/// its own.
struct YA_RHI_BACKEND_API GLState
{
    static constexpr uint32_t kMaxVertexSlots = 8;

    struct VertexSlot
    {
        GLuint   buffer = 0;
        uint64_t offset = 0;
    };

    void invalidate();

    /// True when \p program was not current yet, so the caller must (re)apply
    /// the vertex layout that belongs to it.
    bool useProgram(GLuint program);
    void useVertexArray(GLuint vao);
    void useVertexBuffer(uint32_t slot, GLuint buffer, uint64_t offset);
    void useIndexBuffer(GLuint buffer, uint64_t offset, bool use16BitIndices);
    void useFramebuffer(GLuint framebuffer);
    void setViewport(float x, float y, float width, float height);
    /// The window-depth window a clip-space z is mapped into. GL applies this to every draw, so
    /// a backend that drops it silently tests against the default range instead of the range the
    /// RHI viewport declared.
    void setDepthRange(float minDepth, float maxDepth);
    void setScissor(int32_t x, int32_t y, uint32_t width, uint32_t height);
    void setScissorEnabled(bool enabled);

    [[nodiscard]] GLuint            program() const { return _program; }
    [[nodiscard]] GLuint            vertexArray() const { return _vao; }
    [[nodiscard]] GLuint            framebuffer() const { return _framebuffer; }
    [[nodiscard]] GLuint            indexBuffer() const { return _indexBuffer; }
    [[nodiscard]] uint64_t          indexOffset() const { return _indexOffset; }
    [[nodiscard]] bool              indexUses16Bit() const { return _index16; }
    [[nodiscard]] const VertexSlot& vertexSlot(uint32_t slot) const { return _vertexSlots[slot]; }

  private:
    GLuint                                  _program     = 0;
    GLuint                                  _vao         = 0;
    GLuint                                  _framebuffer = 0;
    GLuint                                  _indexBuffer = 0;
    uint64_t                                _indexOffset = 0;
    bool                                    _index16     = false;
    std::array<VertexSlot, kMaxVertexSlots> _vertexSlots{};
    float                                   _viewport[4]    = {0.0f, 0.0f, 0.0f, 0.0f};
    float                                   _depthRange[2]  = {0.0f, 1.0f};
    int32_t                                 _scissor[4]     = {0, 0, 0, 0};
    bool                                    _scissorEnabled = false;
};

} // namespace ya

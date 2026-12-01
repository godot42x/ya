#include "GLState.h"

#include "GLErrorCheckpoint.h"

#include <cstring>

namespace ya
{

void GLState::invalidate()
{
    *this = GLState{};
}

bool GLState::useProgram(GLuint program)
{
    _program = program;
    glUseProgram(program);
    YA_GL_PROBE("GLState.useProgram");
    return true;
}

void GLState::useVertexArray(GLuint vao)
{
    if (_vao == vao) {
        return;
    }
    _vao = vao;
    glBindVertexArray(vao);
}

void GLState::useVertexBuffer(uint32_t slot, GLuint buffer, uint64_t offset)
{
    if (slot >= kMaxVertexSlots) {
        return;
    }
    VertexSlot& bound = _vertexSlots[slot];
    bound.buffer      = buffer;
    bound.offset      = offset;
}

void GLState::useIndexBuffer(GLuint buffer, uint64_t offset, bool use16BitIndices)
{
    _indexBuffer = buffer;
    _indexOffset = offset;
    _index16     = use16BitIndices;
}

void GLState::useFramebuffer(GLuint framebuffer)
{
    if (_framebuffer == framebuffer) {
        return;
    }
    _framebuffer = framebuffer;
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
}

void GLState::setDepthRange(float minDepth, float maxDepth)
{
    const float range[2] = {minDepth, maxDepth};
    if (std::memcmp(_depthRange, range, sizeof(_depthRange)) == 0) {
        return;
    }
    _depthRange[0] = minDepth;
    _depthRange[1] = maxDepth;
    glDepthRange(static_cast<GLdouble>(minDepth), static_cast<GLdouble>(maxDepth));
}

void GLState::setViewport(float x, float y, float width, float height)
{
    const float rect[4] = {x, y, width, height};
    if (std::memcmp(_viewport, rect, sizeof(_viewport)) == 0) {
        return;
    }
    _viewport[0] = x;
    _viewport[1] = y;
    _viewport[2] = width;
    _viewport[3] = height;
    glViewport(static_cast<GLint>(x), static_cast<GLint>(y), static_cast<GLsizei>(width), static_cast<GLsizei>(height));
}

void GLState::setScissor(int32_t x, int32_t y, uint32_t width, uint32_t height)
{
    const int32_t rect[4] = {x, y, static_cast<int32_t>(width), static_cast<int32_t>(height)};
    if (std::memcmp(_scissor, rect, sizeof(_scissor)) == 0) {
        return;
    }
    std::memcpy(_scissor, rect, sizeof(_scissor));
    glScissor(x, y, static_cast<GLsizei>(width), static_cast<GLsizei>(height));
}

void GLState::setScissorEnabled(bool enabled)
{
    if (_scissorEnabled == enabled) {
        return;
    }
    _scissorEnabled = enabled;
    if (enabled) {
        glEnable(GL_SCISSOR_TEST);
    }
    else {
        glDisable(GL_SCISSOR_TEST);
    }
}

} // namespace ya

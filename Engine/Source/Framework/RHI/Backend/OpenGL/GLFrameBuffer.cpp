#include "GLFrameBuffer.h"

#include "GLErrorCheckpoint.h"

#include "GLRender.h"

#include "Core/Log.h"
#include "RHI/Render.h"

#include <atomic>
#include <vector>

namespace ya
{

namespace
{

/// One counter per image is the right scope: they describe what this backend did, and a
/// duplicate across images can only make a diagnostic noisier, never wrong.
std::atomic<uint64_t> g_framebuffersCreated{0};
std::atomic<uint64_t> g_framebuffersDeleted{0};

/// The texture name an image in this framebuffer stands for, or 0.
///
/// In this backend an image handle IS the texture name (see OpenGLImage::getHandle),
/// not a pointer to the wrapper.
GLuint textureNameOf(const IImage* image)
{
    if (image == nullptr) {
        return 0;
    }
    return static_cast<GLuint>(reinterpret_cast<uintptr_t>(image->getHandle().ptr));
}

GLuint textureNameOf(const stdptr<IImage>& image)
{
    return textureNameOf(image.get());
}

/// Attach one subresource of an image to the bound framebuffer.
///
/// An array, cube-array or 3D image is never attached as a whole: the layer is an argument of the
/// attachment call, and attaching the name with glFramebufferTexture2D leaves GL_INVALID_OPERATION
/// behind and the framebuffer incomplete. The mip level is an argument too: a pass that renders
/// into one level of a chain must attach that level, or it writes level 0.
void attachImage(GLenum attachment, IImage* image, uint32_t layer, uint32_t mip)
{
    const GLuint texture = textureNameOf(image);
    if (texture == 0) {
        return;
    }
    const auto* glImage = dynamic_cast<const OpenGLImage*>(image);
    const GLenum target = glImage != nullptr ? glImage->glTarget() : GL_TEXTURE_2D;
    const GLint level = static_cast<GLint>(mip);
    switch (target) {
    case GL_TEXTURE_2D_ARRAY:
    case GL_TEXTURE_CUBE_MAP_ARRAY:
    case GL_TEXTURE_3D:
        glFramebufferTextureLayer(GL_FRAMEBUFFER, attachment, texture, level, static_cast<GLint>(layer));
        break;
    case GL_TEXTURE_CUBE_MAP:
        glFramebufferTexture2D(GL_FRAMEBUFFER,
                               attachment,
                               GL_TEXTURE_CUBE_MAP_POSITIVE_X + static_cast<GLenum>(layer),
                               texture,
                               level);
        break;
    default:
        glFramebufferTexture2D(GL_FRAMEBUFFER, attachment, GL_TEXTURE_2D, texture, level);
        break;
    }
}

} // namespace

uint64_t GLFrameBuffer::createdCount()
{
    return g_framebuffersCreated.load();
}

uint64_t GLFrameBuffer::deletedCount()
{
    return g_framebuffersDeleted.load();
}

GLFrameBuffer::GLFrameBuffer(GLRender& render) : _render(render) {}

GLFrameBuffer::~GLFrameBuffer()
{
    destroyFramebuffer();
}

void GLFrameBuffer::destroyFramebuffer()
{
    if (_fbo == 0) {
        return;
    }
    // A deleted name must not stay in the state cache: the next bind would think
    // it is already current and issue no call at all.
    if (_render.state().framebuffer() == _fbo) {
        _render.state().useFramebuffer(0);
    }
    glDeleteFramebuffers(1, &_fbo);
    g_framebuffersDeleted.fetch_add(1);
    _fbo                  = 0;
    _colorAttachmentCount = 0;
}

bool GLFrameBuffer::onRecreate(const FrameBufferCreateInfo& ci)
{
    const GLuint previous  = _render.state().framebuffer();
    const GLuint replacing = _fbo;
    destroyFramebuffer();

    _extent = Extent2D{.width = ci.width, .height = ci.height};
    if (_extent.width == 0 || _extent.height == 0) {
        // A caller that describes its targets but not their size still means "the
        // size those images have".
        for (const auto& image : ci.colorImages) {
            if (image) {
                _extent = Extent2D{.width = image->getWidth(), .height = image->getHeight()};
                break;
            }
        }
        if ((_extent.width == 0 || _extent.height == 0) && ci.depthImages) {
            _extent = Extent2D{.width = ci.depthImages->getWidth(), .height = ci.depthImages->getHeight()};
        }
    }

    YA_GL_PROBE("GLFrameBuffer.pending");
    glGenFramebuffers(1, &_fbo);
    if (_fbo == 0) {
        YA_CORE_ERROR("GLFrameBuffer: glGenFramebuffers failed for '{}'", _label);
        return false;
    }
    g_framebuffersCreated.fetch_add(1);
    _render.state().useFramebuffer(_fbo);

    std::vector<GLenum> drawBuffers;
    for (size_t index = 0; index < ci.colorImages.size(); ++index) {
        const GLuint texture = textureNameOf(ci.colorImages[index]);
        if (texture == 0) {
            continue;
        }
        const GLenum attachment = GL_COLOR_ATTACHMENT0 + static_cast<GLenum>(drawBuffers.size());
        const uint32_t layer    = index < ci.colorLayers.size() ? ci.colorLayers[index] : 0;
        const uint32_t mip      = index < ci.colorMips.size() ? ci.colorMips[index] : 0;
        attachImage(attachment, ci.colorImages[index].get(), layer, mip);
        drawBuffers.push_back(attachment);
    }

    // A framebuffer with no colour attachment still needs glDrawBuffers set once,
    // or GL reports an incomplete FBO for the depth-only (shadow) case.
    if (drawBuffers.empty()) {
        const GLenum none = GL_NONE;
        glDrawBuffers(1, &none);
        glReadBuffer(GL_NONE);
    }
    else {
        glDrawBuffers(static_cast<GLsizei>(drawBuffers.size()), drawBuffers.data());
    }

    if (ci.depthImages != nullptr) {
        // A combined depth/stencil format has to be attached as DEPTH_STENCIL: on
        // GL_DEPTH_ATTACHMENT the stencil half silently does not exist.
        const bool combined = EFormat::isDepthStencilFormat(ci.depthImages->getFormat());
        attachImage(combined ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT, ci.depthImages.get(), ci.depthLayer,
                    ci.depthMip);
    }

    YA_GL_PROBE("GLFrameBuffer.attachments");

    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    // Leave the context as it was found: the name it had is gone when that name
    // was the one being replaced.
    _render.state().useFramebuffer(previous == replacing ? 0 : previous);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        // Named, not silent: an incomplete FBO draws nothing, and the reason is
        // never visible in the frame it failed to produce.
        YA_CORE_ERROR("GLFrameBuffer: '{}' is incomplete (status {:#x}, {} colour attachment(s), {}x{})", _label, status, drawBuffers.size(), _extent.width, _extent.height);
        destroyFramebuffer();
        return false;
    }

    _colorAttachmentCount = static_cast<uint32_t>(drawBuffers.size());
    YA_CORE_TRACE("GLFrameBuffer: '{}' {}x{} ({} colour attachment(s))", _label, _extent.width, _extent.height, _colorAttachmentCount);
    return true;
}

bool GLFrameBuffer::begin(CommandBuffer* commandBuffer)
{
    (void)commandBuffer;
    if (_fbo == 0) {
        return false;
    }
    _render.state().useFramebuffer(_fbo);
    _render.state().setViewport(0.0f, 0.0f, static_cast<float>(_extent.width), static_cast<float>(_extent.height));
    return true;
}

bool GLFrameBuffer::end(CommandBuffer* commandBuffer)
{
    (void)commandBuffer;
    // Back to the window's default framebuffer, which is what the presentation
    // path expects after a pass closes.
    _render.state().useFramebuffer(0);
    return true;
}

} // namespace ya

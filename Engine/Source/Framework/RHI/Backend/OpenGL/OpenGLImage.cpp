#include "OpenGLImage.h"

#include "GLErrorCheckpoint.h"
#include "GLMemoryLedger.h"
#include "OpenGLFormat.h"

#include "Core/Log.h"

#include <algorithm>
#include <cstdint>

namespace ya
{

namespace
{

/// The compressed image size of one level. GL wants the byte count of the
/// storage it is asked to allocate, and the engine's format table already
/// knows the block extent and block size; deriving it here keeps the two from
/// disagreeing about what a BC7 level costs.
GLsizei compressedLevelBytes(EFormat::T format, uint32_t width, uint32_t height)
{
    const EFormat::CompressedBlockExtent block = EFormat::getCompressedBlockExtent(format);
    const uint32_t blocksX = std::max(1u, (width + block.width - 1) / block.width);
    const uint32_t blocksY = std::max(1u, (height + block.height - 1) / block.height);
    return static_cast<GLsizei>(blocksX * blocksY * EFormat::getPixelSize(format));
}

void logGlError(const char* what, const std::string& label)
{
    // GL hands the error to whoever asks next, so the drain happens here, at the
    // call that owned the work, instead of at whatever unrelated call asks first.
    gl::checkpointGLErrors("OpenGLImage", what, label, "the GL call failed");
}

uint32_t levelExtent(uint32_t base, uint32_t level)
{
    return std::max(1u, base >> level);
}

} // namespace

OpenGLImage::OpenGLImage(const ImageCreateInfo& ci)
    : _format(ci.format)
    , _usage(ci.usage)
    , _layout(ci.initialLayout)
    , _label(ci.label)
{
    _width       = ci.extent.width;
    _height      = ci.extent.height;
    _depth       = ci.extent.depth == 0 ? 1 : ci.extent.depth;
    _mipLevels   = ci.mipLevels == 0 ? 1 : ci.mipLevels;
    _arrayLayers = ci.arrayLayers == 0 ? 1 : ci.arrayLayers;
    _memoryClass = ci.memoryClass;
    _samples     = static_cast<uint32_t>(ci.samples);

    createStorage(ci);

    if (_handle != 0) {
        _byteSize = EFormat::getImageByteSize(_format, _width, _height, _depth, _mipLevels, _arrayLayers, _samples);
        gl::GLMemoryLedger::get().addImage(_memoryClass, _usage, _byteSize, _label);
    }
}

OpenGLImage::OpenGLImage(const ImportedImageDesc& desc)
    : _format(desc.format)
    , _usage(desc.usage)
    , _layout(desc.initialLayout)
    , _label(desc.label)
{
    _width       = desc.extent.width;
    _height      = desc.extent.height;
    _depth       = desc.extent.depth == 0 ? 1 : desc.extent.depth;
    _mipLevels   = desc.mipLevels == 0 ? 1 : desc.mipLevels;
    _arrayLayers = desc.arrayLayers == 0 ? 1 : desc.arrayLayers;
    _owned       = desc.ownership == EImportedImageOwnership::OwnedNative;

    wrapImported(desc);
}

OpenGLImage::~OpenGLImage()
{
    if (_byteSize != 0) {
        gl::GLMemoryLedger::get().releaseImage(_memoryClass, _usage, _byteSize);
        _byteSize = 0;
    }
    // A borrowed name belongs to whoever handed it over; deleting it here would
    // destroy a texture the importer still owns.
    if (_handle != 0 && _owned) {
        glDeleteTextures(1, &_handle);
    }
    _handle = 0;
}

ImageHandle OpenGLImage::getHandle() const
{
    return ImageHandle(reinterpret_cast<void*>(static_cast<uintptr_t>(_handle)));
}

void OpenGLImage::createStorage(const ImageCreateInfo& ci)
{
    if (_width == 0 || _height == 0) {
        YA_CORE_ERROR("OpenGLImage: '{}' has an empty extent ({}x{})", _label, _width, _height);
        return;
    }

    const bool bCompressed = glFormatIsCompressed(_format);
    const bool bDepth      = glFormatIsDepth(_format);
    const bool bCube       = (ci.flags & EImageCreateFlag::CubeCompatible) != 0;
    const bool bArray      = ci.isArrayTexture;
    const bool bMultisample = ci.samples != ESampleCount::Sample_1;

    GLenum internal = 0;
    GLenum external = 0;
    GLenum uploadType = 0;
    if (!glFormatOf(_format, internal, external, uploadType)) {
        YA_CORE_ERROR("OpenGLImage: '{}' asks for an unsupported GL format ({})", _label,
                      static_cast<int>(_format));
        return;
    }

    // Validation before allocation: a wrong shape must be refused by name, not
    // produce a texture object that samples black or renders nothing.
    if (bCube && (_arrayLayers == 0 || _arrayLayers % 6 != 0)) {
        // Six faces is one cube; a multiple of six is a cube array, one cube per six layers -- the
        // shape a point shadow's faces take (six faces per light). Anything else has no GL target.
        YA_CORE_ERROR("OpenGLImage: '{}' is cube-compatible but has {} layers (a multiple of 6)",
                      _label, _arrayLayers);
        return;
    }
    if (bArray && (_depth != 1 || bCube)) {
        // An array texture is a stack of 2D slices: a 3D extent or a cube flag would leave the target
        // ambiguous, and picking one silently is how a page samples the wrong dimension.
        YA_CORE_ERROR("OpenGLImage: '{}' asks for array storage with depth={} and cube={}",
                      _label, _depth, bCube);
        return;
    }
    if (bMultisample) {
        if (_depth != 1 || _arrayLayers != 1 || bCube || bArray || _mipLevels != 1) {
            YA_CORE_ERROR("OpenGLImage: '{}' asks for a multisample shape this backend does not "
                          "create (depth={}, layers={}, cube={}, mips={})",
                          _label, _depth, _arrayLayers, bCube, _mipLevels);
            return;
        }
        if (bDepth && glFormatHasStencil(_format)) {
            YA_CORE_ERROR("OpenGLImage: '{}' asks for a multisample depth-stencil attachment; GL "
                          "needs the packed depth-stencil imported path here",
                          _label);
            return;
        }
    }

    if (bCube) {
        // Layer indices are faces: layer 0..5 is the first cube, 6..11 the next one.
        _target = _arrayLayers == 6 ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_CUBE_MAP_ARRAY;
    }
    else if (_depth > 1) {
        _target = GL_TEXTURE_3D;
    }
    else if (bArray || _arrayLayers > 1) {
        _target = GL_TEXTURE_2D_ARRAY;
    }
    else {
        _target = GL_TEXTURE_2D;
    }

    // What a previous caller left pending is reported as pending, so this
    // creation can never inherit stale blame, and a stale error is not silently
    // discarded either.
    gl::checkpointGLErrors("OpenGLImage", "pending before creation", _label,
                           "a previous call left an error in the queue");

    YA_GL_PROBE("OpenGLImage.pending");
    glGenTextures(1, &_handle);
    if (_handle == 0) {
        YA_CORE_ERROR("OpenGLImage: glGenTextures failed for '{}'", _label);
        return;
    }
    glBindTexture(_target, _handle);
    YA_GL_PROBE("OpenGLImage.bind");

    if (bMultisample) {
        glTexImage2DMultisample(_target, static_cast<GLsizei>(ci.samples), internal,
                                static_cast<GLsizei>(_width), static_cast<GLsizei>(_height), GL_TRUE);
        logGlError("glTexImage2DMultisample", _label);
    }
    else if (bCompressed) {
        for (uint32_t level = 0; level < _mipLevels && _handle != 0; ++level) {
            const uint32_t levelWidth  = levelExtent(_width, level);
            const uint32_t levelHeight = levelExtent(_height, level);
            const GLsizei  bytes       = compressedLevelBytes(_format, levelWidth, levelHeight);
            if (_target == GL_TEXTURE_CUBE_MAP) {
                for (uint32_t face = 0; face < 6; ++face) {
                    glCompressedTexImage2D(static_cast<GLenum>(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face),
                                           static_cast<GLint>(level), internal,
                                           static_cast<GLsizei>(levelWidth),
                                           static_cast<GLsizei>(levelHeight), 0, bytes, nullptr);
                }
            }
            else if (_target == GL_TEXTURE_3D || _target == GL_TEXTURE_2D_ARRAY || _target == GL_TEXTURE_CUBE_MAP_ARRAY) {
                const uint32_t levelDepth = _target == GL_TEXTURE_3D ? levelExtent(_depth, level)
                                                                     : _arrayLayers;
                glCompressedTexImage3D(_target, static_cast<GLint>(level), internal,
                                       static_cast<GLsizei>(levelWidth),
                                       static_cast<GLsizei>(levelHeight),
                                       static_cast<GLsizei>(levelDepth), 0,
                                       bytes * static_cast<GLsizei>(levelDepth), nullptr);
            }
            else {
                glCompressedTexImage2D(_target, static_cast<GLint>(level), internal,
                                       static_cast<GLsizei>(levelWidth),
                                       static_cast<GLsizei>(levelHeight), 0, bytes, nullptr);
            }
        }
        logGlError("glCompressedTexImage2D", _label);
    }
    else if (_target == GL_TEXTURE_2D && glTexStorage2D != nullptr) {
        // GL 4.2 / ARB_texture_storage. macOS tops out at 4.1, where the entry
        // point is null; the loop below defines the same levels with
        // glTexImage2D. The RHI treats a resize as "create a new image", so
        // immutable storage buys nothing here either way.
        glTexStorage2D(_target, static_cast<GLsizei>(_mipLevels), internal,
                       static_cast<GLsizei>(_width), static_cast<GLsizei>(_height));
        logGlError("glTexStorage2D", _label);
    }
    else {
        for (uint32_t level = 0; level < _mipLevels && _handle != 0; ++level) {
            const uint32_t levelWidth  = levelExtent(_width, level);
            const uint32_t levelHeight = levelExtent(_height, level);
            if (_target == GL_TEXTURE_CUBE_MAP) {
                // A cube's six faces are separate images, each defined on its
                // own face target; no single call allocates the cube.
                for (uint32_t face = 0; face < 6; ++face) {
                    glTexImage2D(static_cast<GLenum>(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face),
                                 static_cast<GLint>(level), static_cast<GLint>(internal),
                                 static_cast<GLsizei>(levelWidth),
                                 static_cast<GLsizei>(levelHeight), 0, external, uploadType, nullptr);
                }
            }
            else if (_target == GL_TEXTURE_3D || _target == GL_TEXTURE_2D_ARRAY || _target == GL_TEXTURE_CUBE_MAP_ARRAY) {
                const uint32_t levelDepth =
                    _target == GL_TEXTURE_3D ? levelExtent(_depth, level) : _arrayLayers;
                glTexImage3D(_target, static_cast<GLint>(level), static_cast<GLint>(internal),
                             static_cast<GLsizei>(levelWidth), static_cast<GLsizei>(levelHeight),
                             static_cast<GLsizei>(levelDepth), 0, external, uploadType, nullptr);
            }
            else {
                glTexImage2D(_target, static_cast<GLint>(level), static_cast<GLint>(internal),
                             static_cast<GLsizei>(levelWidth), static_cast<GLsizei>(levelHeight), 0,
                             external, uploadType, nullptr);
            }
        }
        logGlError("glTexImage2D", _label);
    }

    YA_GL_PROBE("OpenGLImage.allocate");

    if (_handle != 0) {
        // Sampling state (filter/wrap) lives on the sampler object; the level
        // range belongs to the texture and is what makes a mipmap sampling mode
        // complete for a one-level image.
        glTexParameteri(_target, GL_TEXTURE_BASE_LEVEL, 0);
        glTexParameteri(_target, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(_mipLevels - 1));
    }
    glBindTexture(_target, 0);
    YA_GL_PROBE("OpenGLImage.params");

    if (logGlError("OpenGLImage creation", _label); _handle != 0) {
        YA_CORE_TRACE("OpenGLImage: '{}' {}x{} format={} mips={} layers={} target=0x{:x}", _label,
                      _width, _height, static_cast<int>(_format), _mipLevels, _arrayLayers, _target);
    }
}

void OpenGLImage::wrapImported(const ImportedImageDesc& desc)
{
    if (desc.nativeHandle == nullptr) {
        YA_CORE_ERROR("OpenGLImage: imported '{}' has no native GL texture name", _label);
        return;
    }
    _handle = static_cast<GLuint>(reinterpret_cast<uintptr_t>(desc.nativeHandle));
    _target = _depth > 1 ? GL_TEXTURE_3D : (_arrayLayers > 1 ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D);
}

} // namespace ya

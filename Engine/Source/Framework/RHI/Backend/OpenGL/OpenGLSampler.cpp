#include "OpenGLSampler.h"

#include "GLErrorCheckpoint.h"

#include "Core/Log.h"

namespace ya
{

namespace
{

GLint toGLMinFilter(EFilter::T filter, ESamplerMipmapMode::T mipmap)
{
    switch (filter) {
    case EFilter::Nearest:
        return mipmap == ESamplerMipmapMode::Linear ? GL_NEAREST_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_NEAREST;
    case EFilter::Linear:
    case EFilter::CubicExt:
    case EFilter::CubicImg:
        return mipmap == ESamplerMipmapMode::Linear ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR_MIPMAP_NEAREST;
    }
    return GL_LINEAR_MIPMAP_LINEAR;
}

GLint toGLMagFilter(EFilter::T filter)
{
    return filter == EFilter::Nearest ? GL_NEAREST : GL_LINEAR;
}

GLint toGLWrap(ESamplerAddressMode::T mode)
{
    switch (mode) {
    case ESamplerAddressMode::Repeat:         return GL_REPEAT;
    case ESamplerAddressMode::MirroredRepeat: return GL_MIRRORED_REPEAT;
    case ESamplerAddressMode::ClampToEdge:    return GL_CLAMP_TO_EDGE;
    case ESamplerAddressMode::ClampToBorder:  return GL_CLAMP_TO_BORDER;
    }
    return GL_REPEAT;
}

GLint toGLCompareOp(ECompareOp::T op)
{
    switch (op) {
    case ECompareOp::Never:        return GL_NEVER;
    case ECompareOp::Less:         return GL_LESS;
    case ECompareOp::Equal:        return GL_EQUAL;
    case ECompareOp::LessOrEqual:  return GL_LEQUAL;
    case ECompareOp::Greater:      return GL_GREATER;
    case ECompareOp::NotEqual:     return GL_NOTEQUAL;
    case ECompareOp::GreaterOrEqual: return GL_GEQUAL;
    case ECompareOp::Always:       return GL_ALWAYS;
    }
    return GL_ALWAYS;
}

} // namespace

OpenGLSampler::OpenGLSampler(const SamplerDesc& desc)
    : _label(desc.label)
{
    // The RHI's desc is the spec; a field GL cannot express (anisotropy on a
    // driver without the extension, unnormalized coordinates) is reported
    // instead of silently sampled differently.
    YA_GL_PROBE("OpenGLSampler.pending");
    glGenSamplers(1, &_handle);
    if (_handle == 0) {
        YA_CORE_ERROR("OpenGLSampler: glGenSamplers failed for '{}'", _label);
        return;
    }

    glSamplerParameteri(_handle, GL_TEXTURE_MIN_FILTER, toGLMinFilter(desc.minFilter, desc.mipmapMode));
    glSamplerParameteri(_handle, GL_TEXTURE_MAG_FILTER, toGLMagFilter(desc.magFilter));
    glSamplerParameteri(_handle, GL_TEXTURE_WRAP_S, toGLWrap(desc.addressModeU));
    glSamplerParameteri(_handle, GL_TEXTURE_WRAP_T, toGLWrap(desc.addressModeV));
    glSamplerParameteri(_handle, GL_TEXTURE_WRAP_R, toGLWrap(desc.addressModeW));
    glSamplerParameterf(_handle, GL_TEXTURE_LOD_BIAS, desc.mipLodBias);
    glSamplerParameterf(_handle, GL_TEXTURE_MIN_LOD, desc.minLod);
    glSamplerParameterf(_handle, GL_TEXTURE_MAX_LOD, desc.maxLod);
    glSamplerParameteri(_handle, GL_TEXTURE_COMPARE_MODE,
                        desc.compareEnable ? GL_COMPARE_REF_TO_TEXTURE : GL_NONE);
    glSamplerParameteri(_handle, GL_TEXTURE_COMPARE_FUNC, toGLCompareOp(desc.compareOp));

    if (desc.anisotropyEnable) {
        // GL clamps to the driver's maximum, so the value asks for
        // maxAnisotropy and the driver reports what it grants.
        glSamplerParameterf(_handle, 0x84FE /* GL_TEXTURE_MAX_ANISOTROPY */, desc.maxAnisotropy);
    }

    if (desc.unnormalizedCoordinates) {
        YA_CORE_WARN("OpenGLSampler: '{}' asks for unnormalized coordinates; desktop GL sampler "
                     "objects have no such switch and the coordinates stay normalized",
                     _label);
    }

    static const GLfloat transparentBlack[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    static const GLfloat opaqueBlack[4]      = {0.0f, 0.0f, 0.0f, 1.0f};
    static const GLfloat opaqueWhite[4]      = {1.0f, 1.0f, 1.0f, 1.0f};
    switch (desc.borderColor.type) {
    case SamplerDesc::FloatTransparentBlack:
    case SamplerDesc::IntTransparentBlack:
        glSamplerParameterfv(_handle, GL_TEXTURE_BORDER_COLOR, transparentBlack);
        break;
    case SamplerDesc::FloatOpaqueBlack:
    case SamplerDesc::IntOpaqueBlack:
        glSamplerParameterfv(_handle, GL_TEXTURE_BORDER_COLOR, opaqueBlack);
        break;
    case SamplerDesc::FloatOpaqueWhite:
    case SamplerDesc::IntOpaqueWhite:
        glSamplerParameterfv(_handle, GL_TEXTURE_BORDER_COLOR, opaqueWhite);
        break;
    case SamplerDesc::Custom:
        glSamplerParameterfv(_handle, GL_TEXTURE_BORDER_COLOR, &desc.borderColor.color.x);
        break;
    }

    YA_GL_PROBE("OpenGLSampler.create");

    if (const GLenum error = glGetError(); error != GL_NO_ERROR) {
        YA_CORE_ERROR("OpenGLSampler: '{}' failed with GL error 0x{:x}", _label, error);
        glDeleteSamplers(1, &_handle);
        _handle = 0;
    }
}

OpenGLSampler::~OpenGLSampler()
{
    if (_handle != 0) {
        glDeleteSamplers(1, &_handle);
    }
    _handle = 0;
}

SamplerHandle OpenGLSampler::getHandle() const
{
    return SamplerHandle(reinterpret_cast<void*>(static_cast<uintptr_t>(_handle)));
}

} // namespace ya

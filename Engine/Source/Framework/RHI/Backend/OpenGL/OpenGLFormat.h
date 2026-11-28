#pragma once

#include "RHI/RenderDefines.h"

#include "glad/glad.h"

namespace ya
{

/// The GL (internal, external, upload type) triple a format is stored and
/// transferred with.
///
/// False when this backend has no equivalent: the caller reports the format
/// instead of substituting another one. A silent channel swap is how a
/// "white texture" bug is born, and it survives every test that only checks
/// that a texture object exists.
///
/// Compressed formats answer an internal format only (external/type are 0):
/// their contents arrive through glCompressedTexSubImage*, which names no
/// external pair.
[[nodiscard]] bool glFormatOf(EFormat::T format,
                              GLenum&    internalFormat,
                              GLenum&    externalFormat,
                              GLenum&    uploadType);

/// Whether this format's GL texture packs depth and stencil in one texel. The
/// attachment points and the clear entry point differ between the two kinds:
/// a D32 attachment cleared with glClearBufferfi is an error, and a D24S8
/// attachment attached to GL_DEPTH_ATTACHMENT renders without a stencil.
[[nodiscard]] bool glFormatHasStencil(EFormat::T format);

/// Whether uploads for this format go through the compressed entry points.
[[nodiscard]] bool glFormatIsCompressed(EFormat::T format);

/// Whether this format's GL internal format has a sized depth component. A
/// depth attachment must be created as a texture, not as a sampled color one.
[[nodiscard]] bool glFormatIsDepth(EFormat::T format);

} // namespace ya

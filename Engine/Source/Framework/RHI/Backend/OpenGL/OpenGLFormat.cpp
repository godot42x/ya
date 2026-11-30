#include "OpenGLFormat.h"

namespace ya
{

namespace
{

// GL enum values that the loader's header does not spell.
//
// The installed glad header is generated for the core profile with no
// extensions, so the tokens that name a driver EXTENSION (S3TC, ASTC) are
// absent even on a driver that supports it. The values below are the spec's
// numbers, not invented ones. Whether a compressed format can actually be
// created is decided by the driver at glCompressedTexImage (the image reports
// the GL error), never by these constants being in scope.
constexpr GLenum kCompressedRgbS3tcDxt1        = 0x83F0; // GL_COMPRESSED_RGB_S3TC_DXT1_EXT
constexpr GLenum kCompressedRgbaS3tcDxt1       = 0x83F1; // GL_COMPRESSED_RGBA_S3TC_DXT1_EXT
constexpr GLenum kCompressedSrgbS3tcDxt1       = 0x8C4C; // GL_COMPRESSED_SRGB_S3TC_DXT1_EXT
constexpr GLenum kCompressedSrgbaS3tcDxt1      = 0x8C4D; // GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT
constexpr GLenum kCompressedRgbaS3tcDxt5       = 0x83F3; // GL_COMPRESSED_RGBA_S3TC_DXT5_EXT
constexpr GLenum kCompressedSrgbaS3tcDxt5      = 0x8C4F; // GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT
constexpr GLenum kCompressedRgbaAstc4x4        = 0x93B0; // GL_COMPRESSED_RGBA_ASTC_4x4_KHR
constexpr GLenum kCompressedRgbaAstc5x5        = 0x93B1; // GL_COMPRESSED_RGBA_ASTC_5x5_KHR
constexpr GLenum kCompressedRgbaAstc6x6        = 0x93B2; // GL_COMPRESSED_RGBA_ASTC_6x6_KHR
constexpr GLenum kCompressedRgbaAstc8x8        = 0x93B3; // GL_COMPRESSED_RGBA_ASTC_8x8_KHR
constexpr GLenum kCompressedRgbaAstc10x10      = 0x93B4; // GL_COMPRESSED_RGBA_ASTC_10x10_KHR
constexpr GLenum kCompressedSrgbaAstc4x4       = 0x93D0; // GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x4_KHR
constexpr GLenum kCompressedSrgbaAstc5x5       = 0x93D1; // GL_COMPRESSED_SRGB8_ALPHA8_ASTC_5x5_KHR
constexpr GLenum kCompressedSrgbaAstc6x6       = 0x93D2; // GL_COMPRESSED_SRGB8_ALPHA8_ASTC_6x6_KHR
constexpr GLenum kCompressedSrgbaAstc8x8       = 0x93D3; // GL_COMPRESSED_SRGB8_ALPHA8_ASTC_8x8_KHR
constexpr GLenum kCompressedSrgbaAstc10x10     = 0x93D4; // GL_COMPRESSED_SRGB8_ALPHA8_ASTC_10x10_KHR

struct GLFormatTriple
{
    GLenum internal = 0;
    GLenum external = 0;
    GLenum type     = 0;
};

/// Only the formats the engine actually creates are mapped. An unmapped format
/// is reported by its numeric value rather than approximated: the GUI layer
/// samples BGRA8/RGBA8/RGBA16F, the render targets are RGBA8/RGBA16F, depth
/// targets are D32/D24S8, and the asset pipeline hands over BC/ASTC/ETC2.
bool lookup(EFormat::T format, GLFormatTriple& out)
{
    switch (format) {
    case EFormat::R8_UNORM:            out = {GL_R8, GL_RED, GL_UNSIGNED_BYTE}; return true;
    case EFormat::R8G8_UNORM:          out = {GL_RG8, GL_RG, GL_UNSIGNED_BYTE}; return true;
    case EFormat::R8G8B8A8_UNORM:      out = {GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE}; return true;
    case EFormat::R8G8B8A8_SRGB:       out = {GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE}; return true;
    // The engine's "BGRA" formats are channel orders of an RGBA8 storage: the
    // data arrives BGRA-ordered, so the upload names BGRA and GL swizzles it
    // into the same texture the RGBA formats use.
    case EFormat::B8G8R8A8_UNORM:      out = {GL_RGBA8, GL_BGRA, GL_UNSIGNED_BYTE}; return true;
    case EFormat::B8G8R8A8_SNORM:      out = {GL_RGBA8_SNORM, GL_BGRA, GL_BYTE}; return true;
    case EFormat::B8G8R8A8_SRGB:       out = {GL_SRGB8_ALPHA8, GL_BGRA, GL_UNSIGNED_BYTE}; return true;
    case EFormat::R32_SFLOAT:          out = {GL_R32F, GL_RED, GL_FLOAT}; return true;
    case EFormat::R32_UINT:            out = {GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT}; return true;
    case EFormat::R16G16B16A16_SFLOAT: out = {GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT}; return true;
    // float32 x4 is what a skinning palette needs: half floats would round the matrices' translation
    // columns, and the palette is a matrix, not a colour.
    case EFormat::R32G32B32A32_SFLOAT: out = {GL_RGBA32F, GL_RGBA, GL_FLOAT}; return true;

    case EFormat::D16_UNORM:           out = {GL_DEPTH_COMPONENT16, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT}; return true;
    case EFormat::D32_SFLOAT:          out = {GL_DEPTH_COMPONENT32F, GL_DEPTH_COMPONENT, GL_FLOAT}; return true;
    case EFormat::D24_UNORM_S8_UINT:   out = {GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8}; return true;
    case EFormat::D32_SFLOAT_S8_UINT:
        out = {GL_DEPTH32F_STENCIL8, GL_DEPTH_STENCIL, GL_FLOAT_32_UNSIGNED_INT_24_8_REV};
        return true;

    case EFormat::BC1_RGB_UNORM_BLOCK:  out = {kCompressedRgbS3tcDxt1}; return true;
    case EFormat::BC1_RGBA_UNORM_BLOCK: out = {kCompressedRgbaS3tcDxt1}; return true;
    case EFormat::BC1_RGB_SRGB_BLOCK:   out = {kCompressedSrgbS3tcDxt1}; return true;
    case EFormat::BC1_RGBA_SRGB_BLOCK:  out = {kCompressedSrgbaS3tcDxt1}; return true;
    case EFormat::BC3_UNORM_BLOCK:      out = {kCompressedRgbaS3tcDxt5}; return true;
    case EFormat::BC3_SRGB_BLOCK:       out = {kCompressedSrgbaS3tcDxt5}; return true;
    case EFormat::BC4_UNORM_BLOCK:      out = {GL_COMPRESSED_RED_RGTC1}; return true;
    case EFormat::BC4_SNORM_BLOCK:      out = {GL_COMPRESSED_SIGNED_RED_RGTC1}; return true;
    case EFormat::BC5_UNORM_BLOCK:      out = {GL_COMPRESSED_RG_RGTC2}; return true;
    case EFormat::BC5_SNORM_BLOCK:      out = {GL_COMPRESSED_SIGNED_RG_RGTC2}; return true;
    case EFormat::BC7_UNORM_BLOCK:      out = {GL_COMPRESSED_RGBA_BPTC_UNORM}; return true;
    case EFormat::BC7_SRGB_BLOCK:       out = {GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM}; return true;

    case EFormat::ASTC_4x4_UNORM_BLOCK:   out = {kCompressedRgbaAstc4x4}; return true;
    case EFormat::ASTC_4x4_SRGB_BLOCK:    out = {kCompressedSrgbaAstc4x4}; return true;
    case EFormat::ASTC_5x5_UNORM_BLOCK:   out = {kCompressedRgbaAstc5x5}; return true;
    case EFormat::ASTC_5x5_SRGB_BLOCK:    out = {kCompressedSrgbaAstc5x5}; return true;
    case EFormat::ASTC_6x6_UNORM_BLOCK:   out = {kCompressedRgbaAstc6x6}; return true;
    case EFormat::ASTC_6x6_SRGB_BLOCK:    out = {kCompressedSrgbaAstc6x6}; return true;
    case EFormat::ASTC_8x8_UNORM_BLOCK:   out = {kCompressedRgbaAstc8x8}; return true;
    case EFormat::ASTC_8x8_SRGB_BLOCK:    out = {kCompressedSrgbaAstc8x8}; return true;
    case EFormat::ASTC_10x10_UNORM_BLOCK: out = {kCompressedRgbaAstc10x10}; return true;
    case EFormat::ASTC_10x10_SRGB_BLOCK:  out = {kCompressedSrgbaAstc10x10}; return true;

    case EFormat::ETC2_R8G8B8_UNORM_BLOCK:   out = {GL_COMPRESSED_RGB8_ETC2}; return true;
    case EFormat::ETC2_R8G8B8_SRGB_BLOCK:    out = {GL_COMPRESSED_SRGB8_ETC2}; return true;
    case EFormat::ETC2_R8G8B8A1_UNORM_BLOCK: out = {GL_COMPRESSED_RGB8_PUNCHTHROUGH_ALPHA1_ETC2}; return true;
    case EFormat::ETC2_R8G8B8A1_SRGB_BLOCK:  out = {GL_COMPRESSED_SRGB8_PUNCHTHROUGH_ALPHA1_ETC2}; return true;
    case EFormat::ETC2_R8G8B8A8_UNORM_BLOCK: out = {GL_COMPRESSED_RGBA8_ETC2_EAC}; return true;
    case EFormat::ETC2_R8G8B8A8_SRGB_BLOCK:  out = {GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC}; return true;

    case EFormat::Undefined:
    case EFormat::ENUM_MAX:
        break;
    }
    return false;
}

/// The compressed internal formats of lookup(). Kept as a switch rather than a
/// range test because the EFormat order is not a "compressed section" promise.
bool isCompressed(EFormat::T format)
{
    switch (format) {
    case EFormat::BC1_RGB_UNORM_BLOCK:
    case EFormat::BC1_RGBA_UNORM_BLOCK:
    case EFormat::BC1_RGB_SRGB_BLOCK:
    case EFormat::BC1_RGBA_SRGB_BLOCK:
    case EFormat::BC3_UNORM_BLOCK:
    case EFormat::BC3_SRGB_BLOCK:
    case EFormat::BC4_UNORM_BLOCK:
    case EFormat::BC4_SNORM_BLOCK:
    case EFormat::BC5_UNORM_BLOCK:
    case EFormat::BC5_SNORM_BLOCK:
    case EFormat::BC7_UNORM_BLOCK:
    case EFormat::BC7_SRGB_BLOCK:
    case EFormat::ASTC_4x4_UNORM_BLOCK:
    case EFormat::ASTC_4x4_SRGB_BLOCK:
    case EFormat::ASTC_5x5_UNORM_BLOCK:
    case EFormat::ASTC_5x5_SRGB_BLOCK:
    case EFormat::ASTC_6x6_UNORM_BLOCK:
    case EFormat::ASTC_6x6_SRGB_BLOCK:
    case EFormat::ASTC_8x8_UNORM_BLOCK:
    case EFormat::ASTC_8x8_SRGB_BLOCK:
    case EFormat::ASTC_10x10_UNORM_BLOCK:
    case EFormat::ASTC_10x10_SRGB_BLOCK:
    case EFormat::ETC2_R8G8B8_UNORM_BLOCK:
    case EFormat::ETC2_R8G8B8_SRGB_BLOCK:
    case EFormat::ETC2_R8G8B8A1_UNORM_BLOCK:
    case EFormat::ETC2_R8G8B8A1_SRGB_BLOCK:
    case EFormat::ETC2_R8G8B8A8_UNORM_BLOCK:
    case EFormat::ETC2_R8G8B8A8_SRGB_BLOCK:
        return true;
    default:
        return false;
    }
}

} // namespace

bool glFormatOf(EFormat::T format, GLenum& internalFormat, GLenum& externalFormat, GLenum& uploadType)
{
    GLFormatTriple triple;
    if (!lookup(format, triple)) {
        return false;
    }
    internalFormat = triple.internal;
    externalFormat = triple.external;
    uploadType     = triple.type;
    return true;
}

bool glFormatHasStencil(EFormat::T format)
{
    return format == EFormat::D24_UNORM_S8_UINT || format == EFormat::D32_SFLOAT_S8_UINT;
}

bool glFormatIsCompressed(EFormat::T format)
{
    return isCompressed(format);
}

bool glFormatIsDepth(EFormat::T format)
{
    return EFormat::isDepthFormat(format);
}

} // namespace ya

#pragma once

#include "RHI/RenderDefines.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ya::gl::glslgen
{

/// The two GLSL families a compatible pipeline is emitted for. Desktop is the
/// 3.30 -> 4.10 core-profile ladder; Es is ESSL 3.00 (WebGL2 / GLES3).
enum class EDialect
{
    Desktop,
    Es,
};

struct StageInput
{
    EShaderStage::T       stage = EShaderStage::Vertex;
    std::vector<uint32_t> spirv; ///< already compiled by Slang; the module mutates a copy
};

/// Decides whether emitted source compiles as the given version for the stage.
/// Empty string = accepted, else the first compiler error. The offline bake
/// passes glslang here; the runtime passes none -- its device version is a single
/// known value, so minVersion == maxVersion and there is nothing to choose.
using VersionValidator = std::function<std::string(EShaderStage::T stage, uint32_t version, const std::string& source)>;

struct Request
{
    std::vector<StageInput> stages;
    EDialect                dialect    = EDialect::Desktop;
    uint32_t                minVersion = 330; ///< desktop ladder floor (ignored for Es: fixed 300)
    uint32_t                maxVersion = 410; ///< desktop ladder cap
    VersionValidator        validator;        ///< optional; see VersionValidator

    /// Emit the negative-height viewport flip (uniform ya_rhi_viewportYSign). Off
    /// by default: it is only meaningful once the GL backend uploads the uniform
    /// every draw, which it does not do yet. Enabling it before then multiplies
    /// every gl_Position.y by an unwritten uniform (= 0) and draws nothing.
    bool emitViewportSign = false;
};

enum class EFailureCode
{
    None,
    EmptyModule,                   ///< no SPIR-V words for a stage
    BadMagic,                      ///< not 0x07230203
    UnsupportedStorageBuffer,      ///< SSBO: the GL compatible pipeline has none
    UnsupportedStorageImage,       ///< storage image: the GL compatible pipeline has none
    UnsupportedPushConstantMember, ///< a push-constant member GL cannot address as a uniform
    UnsupportedStage,              ///< compute / geometry / mesh: outside the compatible pipeline
    NoAcceptableVersion,           ///< every desktop ladder rung was rejected
    BackendError,                  ///< spirv-cross refused the module
};

struct Failure
{
    EFailureCode    code  = EFailureCode::None;
    EShaderStage::T stage = EShaderStage::Vertex;
    std::string     detail; ///< names the offending thing; never empty when code != None
};

/// One uniform block, under the name the emitted GLSL declares (what
/// glGetUniformBlockIndex takes). count is the array length, 1 when not an array.
struct BufferBinding
{
    std::string name;
    uint32_t    set     = 0;
    uint32_t    binding = 0;
    uint32_t    count   = 1;
};

/// One sampled image, under the name the emitted GLSL declares. A separate
/// Texture2D + SamplerState becomes ONE combined sampler named
/// SPIRV_Cross_Combined<image><sampler>; the combined flag says which form this is.
struct TextureBinding
{
    std::string name;
    uint32_t    set     = 0;
    uint32_t    binding = 0;
    uint32_t    count   = 1;
    std::string glslType; ///< e.g. sampler2D, samplerCube, sampler2DArray
    bool        combined = false;
};

/// The scalar a push-constant member is built from: the distinction the GL uniform setters
/// actually make (glUniform4fv / glUniform4iv / glUniform4uiv, and the matrix variants). Kept
/// apart from the bit width because GL has no 64-bit uniform: such a member is refused instead
/// of being narrowed silently.
enum class EScalarKind
{
    Float,
    Int,
    Uint,
    Bool,
};

/// One push-constant member flattened to a plain uniform, addressed as pc.<member>. Scalar,
/// vector and matrix members only; GL has no push constants, so this IS their form.
///
/// offset is the member's place in the SPIR-V push-constant layout -- where the recorder's bytes
/// are sliced from -- and says nothing about the GLSL struct's own layout: the sink writes each
/// member by name and type, never by reinterpreting a block. bytes is the dense size of the
/// member's value (components x columns x 4); a padded matrix stride only moves the next member's
/// offset, never what a setter reads.
struct PushUniform
{
    std::string     name;    ///< the member's own name in the block
    std::string     uniform; ///< the emitted GLSL name to query: <block instance>.<member>, e.g. pc.tint
    EShaderStage::T stage        = EShaderStage::Vertex; ///< the stage whose program reads it
    uint32_t        offset       = 0;
    EScalarKind     kind         = EScalarKind::Float;
    uint32_t        components   = 1; ///< vector width; a matrix's row count
    uint32_t        columns      = 1; ///< 1 for scalars and vectors
    uint32_t        bytes        = 0;
    uint32_t        matrixStride = 0;
    bool            rowMajor     = false;
};

struct Reflection
{
    std::vector<BufferBinding>  buffers;
    std::vector<TextureBinding> textures;
    std::vector<PushUniform>    push;
};

struct StageResult
{
    EShaderStage::T stage   = EShaderStage::Vertex;
    uint32_t        version = 0; ///< the version the emitted source declares
    std::string     source;
    Reflection      reflection;
};

struct Result
{
    std::vector<StageResult> stages;
    std::vector<Failure>     failures;

    /// True when every requested stage produced source and nothing was refused.
    bool ok() const { return failures.empty() && !stages.empty(); }
};

/// The version of this translator itself: bumped when a transform here changes or when the
/// SPIRV-Cross it links is replaced. A cache key that omitted it would keep serving text a
/// different toolchain produced.
inline constexpr uint32_t kToolchainVersion = 1;

/// Translate already-compiled SPIR-V into GLSL for the given dialect/version
/// window. Every transform a compatible pipeline needs is applied here, once:
/// draw-parameter zeroing, clip Z/Y, layout(binding) removal (420pack off),
/// combined-sampler naming, varying rename by location, separate-shader-objects,
/// and the desktop version ladder. Anything GL cannot express is reported by
/// name in Result::failures -- never silently dropped.
YA_SHADER_GLSLGEN_API Result generate(const Request& request);

/// The name a combined sampler takes for an image/sampler pair, so callers and
/// tests can match emitted declarations without re-deriving the spelling.
YA_SHADER_GLSLGEN_API std::string combinedSamplerName(const std::string& image, const std::string& sampler);

} // namespace ya::gl::glslgen

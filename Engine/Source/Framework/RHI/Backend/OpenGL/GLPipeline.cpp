#include "GLPipeline.h"

#include "GLDescriptorSet.h"
#include "GLErrorCheckpoint.h"

#include "GLRender.h"
#include "GLState.h"
#include "GLUnimplemented.h"

#include "RHI/Render.h"
#include "RHI/Shader.h"
#include "RHI/Shader/ShaderInternal.h"
#include "RHI/ShaderGLSL/Generator.h"

#include <Core/Log.h>

#include <algorithm>
#include <format>
#include <string_view>
#include <vector>

namespace ya
{

namespace
{

GLenum blendFactor(EBlendFactor::T factor)
{
    switch (factor) {
    case EBlendFactor::Zero:             return GL_ZERO;
    case EBlendFactor::One:              return GL_ONE;
    case EBlendFactor::SrcColor:         return GL_SRC_COLOR;
    case EBlendFactor::OneMinusSrcColor: return GL_ONE_MINUS_SRC_COLOR;
    case EBlendFactor::DstColor:         return GL_DST_COLOR;
    case EBlendFactor::OneMinusDstColor: return GL_ONE_MINUS_DST_COLOR;
    case EBlendFactor::SrcAlpha:         return GL_SRC_ALPHA;
    case EBlendFactor::OneMinusSrcAlpha: return GL_ONE_MINUS_SRC_ALPHA;
    case EBlendFactor::DstAlpha:         return GL_DST_ALPHA;
    case EBlendFactor::OneMinusDstAlpha: return GL_ONE_MINUS_DST_ALPHA;
    }
    return GL_ONE;
}

GLenum blendOperation(EBlendOp::T operation)
{
    switch (operation) {
    case EBlendOp::Add:             return GL_FUNC_ADD;
    case EBlendOp::Subtract:        return GL_FUNC_SUBTRACT;
    case EBlendOp::ReverseSubtract: return GL_FUNC_REVERSE_SUBTRACT;
    case EBlendOp::Min:             return GL_MIN;
    case EBlendOp::Max:             return GL_MAX;
    }
    return GL_FUNC_ADD;
}

GLenum compareOp(ECompareOp::T op)
{
    switch (op) {
    case ECompareOp::Never:          return GL_NEVER;
    case ECompareOp::Less:           return GL_LESS;
    case ECompareOp::Equal:          return GL_EQUAL;
    case ECompareOp::LessOrEqual:    return GL_LEQUAL;
    case ECompareOp::Greater:        return GL_GREATER;
    case ECompareOp::NotEqual:       return GL_NOTEQUAL;
    case ECompareOp::GreaterOrEqual: return GL_GEQUAL;
    case ECompareOp::Always:         return GL_ALWAYS;
    }
    return GL_LESS;
}

GLuint compileStage(GLenum stage, const char* source, const char* label, const char* stageName)
{
    const GLuint shader = glCreateShader(stage);
    if (shader == 0) {
        YA_CORE_ERROR("GL pipeline '{}': glCreateShader failed for the {} stage", label, stageName);
        return 0;
    }
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);

    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok == GL_FALSE) {
        GLint length = 0;
        glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
        std::string log(static_cast<std::size_t>(length > 1 ? length : 1), '\0');
        glGetShaderInfoLog(shader, static_cast<GLsizei>(log.size()), nullptr, log.data());
        // The source itself is the only evidence when GL reports nothing useful, so
        // the caller that handed it in is named here.
        YA_CORE_ERROR("GL pipeline '{}': the {} stage failed to compile: {}", label, stageName, log.c_str());
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

struct FDeclaredVersion
{
    uint32_t version = 0;
    bool     bEs     = false;
    bool     bFound  = false;
};

FDeclaredVersion parseDeclaredVersion(std::string_view source)
{
    // The directive must precede every other token but comments and whitespace, so
    // reading the head of the source finds it without pretending to be a GLSL
    // preprocessor.
    const std::string_view head = source.substr(0, std::min<std::size_t>(source.size(), 1024));
    const std::size_t      at   = head.find("#version");
    if (at == std::string_view::npos) {
        return {};
    }
    std::string_view  rest       = head.substr(at + 8);
    const std::size_t firstDigit = rest.find_first_of("0123456789");
    if (firstDigit == std::string_view::npos) {
        return {};
    }
    rest.remove_prefix(firstDigit);

    uint32_t    version = 0;
    std::size_t digits  = 0;
    while (digits < rest.size() && rest[digits] >= '0' && rest[digits] <= '9') {
        version = version * 10u + static_cast<uint32_t>(rest[digits] - '0');
        ++digits;
    }

    // The token right after the number names the dialect: "es" is ESSL, a profile
    // keyword ("core", "compatibility") or nothing at all is desktop.
    const std::string_view after   = rest.substr(digits);
    const std::size_t      tokenAt = after.find_first_not_of(" \t");
    bool                   bEs     = false;
    if (tokenAt != std::string_view::npos) {
        const std::size_t tokenEnd = after.find_first_of(" \t\r\n", tokenAt);
        bEs                        = after.substr(tokenAt, tokenEnd == std::string_view::npos ? std::string_view::npos : tokenEnd - tokenAt) == "es";
    }
    return FDeclaredVersion{.version = version, .bEs = bEs, .bFound = true};
}

} // namespace

namespace
{

/// Which named failure a translator refusal is. The split is what tells a caller whether the same
/// shader will run on a newer context (VersionTooLow) or never (RefusedCapability).
gl::EProgramFailure failureFor(gl::glslgen::EFailureCode code)
{
    switch (code) {
    case gl::glslgen::EFailureCode::None:                          return gl::EProgramFailure::None;
    case gl::glslgen::EFailureCode::EmptyModule:                   return gl::EProgramFailure::MissingEntry;
    case gl::glslgen::EFailureCode::NoAcceptableVersion:           return gl::EProgramFailure::VersionTooLow;
    case gl::glslgen::EFailureCode::UnsupportedStorageBuffer:
    case gl::glslgen::EFailureCode::UnsupportedStorageImage:
    case gl::glslgen::EFailureCode::UnsupportedPushConstantMember:
    case gl::glslgen::EFailureCode::UnsupportedStage:              return gl::EProgramFailure::RefusedCapability;
    case gl::glslgen::EFailureCode::BadMagic:
    case gl::glslgen::EFailureCode::BackendError:                  return gl::EProgramFailure::CompileError;
    }
    return gl::EProgramFailure::CompileError;
}

/// The identity of a program under construction: the description's key, the module it actually
/// materialised, this device's GLSL dialect and version, and the translator's version.
///
/// The module is hashed as SPIR-V words rather than as a file name, so two descriptions that load the
/// same words share a key and a recompiled shader gets a new one. The device's answers are in the key
/// because one module becomes different text per dialect and version.
std::string programKeyOf(const ShaderDesc& desc, const ShaderStorage::stage2spirv_t& stages, gl::EGlslDialect dialect,
                         uint32_t glslVersion)
{
    std::vector<shader_internal::ShaderStageSource> materialised;
    for (const EShaderStage::T stage : {EShaderStage::Vertex, EShaderStage::Fragment}) {
        const auto found = stages.find(stage);
        if (found == stages.end()) {
            continue;
        }
        const std::vector<uint32_t>& words = found->second;
        // The hash reads its subject as bytes; the empty path keeps it from hashing a file the loader
        // has already read (and that a missing file would silently skip).
        materialised.push_back(shader_internal::ShaderStageSource{
            .stage  = stage,
            .path   = {},
            .source = std::string(reinterpret_cast<const char*>(words.data()), words.size() * sizeof(uint32_t)),
        });
    }
    // The tag is the generator's identity, the same fact the returned key already carries as
    // `translator:`: a module produced by another generator generation is a module this one has
    // never seen, and reusing it is how a stale shader survives a toolchain bump.
    const uint64_t moduleHash = shader_internal::buildShaderSourceHash(
        materialised, desc.defines, std::to_string(gl::glslgen::kToolchainVersion));
    return std::format("{}|module:{:016x}|{}:{}|translator:{}", desc.cacheKey(), moduleHash, dialect == gl::EGlslDialect::Es ? "essl" : "desktop", glslVersion, gl::glslgen::kToolchainVersion);
}

} // namespace

namespace gl
{

const char* programFailureName(EProgramFailure failure)
{
    switch (failure) {
    case EProgramFailure::None:              return "None";
    case EProgramFailure::MissingEntry:      return "MissingEntry";
    case EProgramFailure::MissingDialect:    return "MissingDialect";
    case EProgramFailure::VersionTooLow:     return "VersionTooLow";
    case EProgramFailure::CompileError:      return "CompileError";
    case EProgramFailure::RefusedCapability: return "RefusedCapability";
    }
    return "Unknown";
}

} // namespace gl

std::string gl::glslSourceRefusal(const char* source, std::string_view label, EGlslDialect dialect,
                                  uint32_t glslVersion)
{
    if (source == nullptr) {
        return std::format("GL pipeline '{}': the stage source is null", label);
    }
    const FDeclaredVersion declared = parseDeclaredVersion(source);
    if (!declared.bFound) {
        return std::format("GL pipeline '{}': its source declares no #version, and a core-profile context would "
                           "compile it as GLSL 110, which cannot declare the layout qualifiers a program here uses; "
                           "declare the version the source is written in ({} {} or below)",
                           label,
                           glslDialectName(dialect),
                           glslVersion);
    }
    const bool bContextEs = dialect == EGlslDialect::Es;
    if (declared.bEs != bContextEs) {
        return std::format("GL pipeline '{}' is written for {} {}, but this context compiles {} {}", label, declared.bEs ? "ESSL" : "desktop GLSL", declared.version, glslDialectName(dialect), glslVersion);
    }
    if (declared.version > glslVersion) {
        return std::format("GL pipeline '{}' is written for {} {}, but this context accepts {} {}; lower the "
                           "source's version or run it on a context that reaches it",
                           label,
                           glslDialectName(dialect),
                           declared.version,
                           glslDialectName(dialect),
                           glslVersion);
    }
    return {};
}

GLGraphicsPipeline::GLGraphicsPipeline(IRender* render)
{
    // The device is the only thing that can answer "which GLSL does this context
    // accept", so a pipeline keeps it rather than a cached copy of the answer.
    _render = dynamic_cast<GLRender*>(render);
}

GLGraphicsPipeline::~GLGraphicsPipeline()
{
    cleanup();
}

void GLGraphicsPipeline::releaseProgram()
{
    if (_program == 0) {
        return;
    }
    if (_render != nullptr) {
        // GL defers deletion until the program stops being current, so leaving it
        // bound would make the next lookups read a name that is already gone.
        if (_render->state().program() == _program) {
            _render->state().useProgram(0);
        }
    }
    glDeleteProgram(_program);
    _program = 0;
}

void GLGraphicsPipeline::cleanup()
{
    if (_vao != 0) {
        glDeleteVertexArrays(1, &_vao);
        _vao = 0;
    }
    // The tables describe a program that no longer exists, and a stale assignment would
    // make the sink bind points the next program never declared.
    _bufferBindings.clear();
    _textureBindings.clear();
    _programKey.clear();
    releaseProgram();
}

std::shared_ptr<GLGraphicsPipeline> GLGraphicsPipeline::create(IRender* render)
{
    return std::shared_ptr<GLGraphicsPipeline>(new GLGraphicsPipeline(render));
}

std::shared_ptr<GLGraphicsPipeline> GLGraphicsPipeline::createFromSource(IRender*                          render,
                                                                         const GLProgramSource&            source,
                                                                         const GraphicsPipelineCreateInfo& ci)
{
    std::shared_ptr<GLGraphicsPipeline> pipeline(new GLGraphicsPipeline(render));
    pipeline->_ci = ci;
    if (!pipeline->build(source)) {
        return nullptr;
    }
    return pipeline;
}

bool GLGraphicsPipeline::failBuild(gl::EProgramFailure code, std::string detail)
{
    if (_lastFailure.detail.empty()) {
        _lastFailure = gl::FProgramFailure{.code = code, .label = _label, .detail = std::move(detail)};
    }
    return false;
}

bool GLGraphicsPipeline::refuseBuild(std::string reason)
{
    YA_CORE_ERROR("GL pipeline '{}': {}", _label, reason);
    _lastFailure = gl::FProgramFailure{.code = gl::EProgramFailure::RefusedCapability, .label = _label, .detail = std::move(reason)};
    return false;
}

bool GLGraphicsPipeline::build(const GLProgramSource& source)
{
    // Fail closed: a rebuild attempt that cannot produce a program must not leave
    // the previous one reachable, or a draw would silently use the old shader with
    // the new descriptor.
    YA_GL_PROBE("GLPipeline.buildStart");
    cleanup();
    _label       = source.label;
    _lastFailure = {};
    if (!declareBindings()) {
        return failBuild(gl::EProgramFailure::RefusedCapability,
                         "a descriptor-set binding this program needs has no GL mapping (see the log line above)");
    }

    if (_render == nullptr) {
        YA_CORE_ERROR("GL pipeline '{}': no GL device, so the context's GLSL version cannot be checked",
                      source.label);
        return failBuild(gl::EProgramFailure::MissingDialect,
                         "no GL device, so the context's GLSL version cannot be checked");
    }
    YA_GL_PROBE("GLPipeline.declareBindings");
    const gl::EGlslDialect dialect = _render->glslDialect();
    const uint32_t         version = _render->glslVersion();

    for (const std::string* stageSource : {&source.vertexGLSL, &source.fragmentGLSL}) {
        const std::string refusal = gl::glslSourceRefusal(stageSource->c_str(), source.label, dialect, version);
        if (!refusal.empty()) {
            YA_CORE_ERROR("{}", refusal);
            return failBuild(gl::EProgramFailure::RefusedCapability, refusal);
        }
    }

    const GLuint vertexShader = compileStage(GL_VERTEX_SHADER, source.vertexGLSL.c_str(), source.label.c_str(), "vertex");
    if (vertexShader == 0) {
        return failBuild(gl::EProgramFailure::CompileError, "the vertex stage did not compile (see the compile log above)");
    }
    const GLuint fragmentShader = compileStage(GL_FRAGMENT_SHADER, source.fragmentGLSL.c_str(), source.label.c_str(), "fragment");
    if (fragmentShader == 0) {
        glDeleteShader(vertexShader);
        return failBuild(gl::EProgramFailure::CompileError,
                         "the fragment stage did not compile (see the compile log above)");
    }

    YA_GL_PROBE("GLPipeline.compileStages");
    _program = glCreateProgram();
    if (_program == 0) {
        glDeleteShader(vertexShader);
        glDeleteShader(fragmentShader);
        YA_CORE_ERROR("GL pipeline '{}': glCreateProgram failed", source.label);
        return failBuild(gl::EProgramFailure::CompileError, "glCreateProgram failed");
    }
    glAttachShader(_program, vertexShader);
    glAttachShader(_program, fragmentShader);
    glLinkProgram(_program);
    YA_GL_PROBE("GLPipeline.link");
    glDeleteShader(vertexShader);
    glDeleteShader(fragmentShader);

    GLint linked = GL_FALSE;
    glGetProgramiv(_program, GL_LINK_STATUS, &linked);
    if (linked == GL_FALSE) {
        GLint length = 0;
        glGetProgramiv(_program, GL_INFO_LOG_LENGTH, &length);
        std::string log(static_cast<std::size_t>(length > 1 ? length : 1), '\0');
        glGetProgramInfoLog(_program, static_cast<GLsizei>(log.size()), nullptr, log.data());
        YA_CORE_ERROR("GL pipeline '{}': linking failed: {}", source.label, log.c_str());
        releaseProgram();
        return failBuild(gl::EProgramFailure::CompileError, std::format("linking failed: {}", log));
    }

    glGenVertexArrays(1, &_vao); // GL 4.1 floor: glCreateVertexArrays is 4.5
    if (_vao == 0) {
        YA_CORE_ERROR("GL pipeline '{}': glGenVertexArrays failed", source.label);
        releaseProgram();
        return failBuild(gl::EProgramFailure::CompileError, "glGenVertexArrays failed");
    }
    if (!linkBindings()) {
        cleanup();
        return failBuild(gl::EProgramFailure::RefusedCapability,
                         "a block, sampler or push-constant member the program declares could not be pointed at in "
                         "the linked program (see the log line above)");
    }

    YA_CORE_TRACE("GL pipeline '{}' built: program={} vao={} ({}, {})", source.label, _program, _vao, glslDialectName(dialect), version);
    return true;
}

std::optional<GLViewportRect> glViewportForGL(float x, float y, float width, float height, std::string* refusal)
{
    const auto refuse = [refusal](std::string reason)
    {
        if (refusal != nullptr) {
            *refusal = std::move(reason);
        }
        return std::optional<GLViewportRect>{};
    };
    if (!(width > 0.0f)) {
        return refuse(std::format("viewport width {} is not positive", width));
    }
    if (height == 0.0f) {
        return refuse("viewport height is zero");
    }
    GLViewportRect rect{.x = x, .y = y, .width = width, .height = height};
    if (height < 0.0f) {
        rect.y      = y + height;
        rect.height = -height;
        rect.ySign  = -1.0f;
    }
    return rect;
}

GLLinkPlan glPlanBindings(const std::vector<DescriptorSetLayoutDesc>&                  sets,
                          const std::map<std::pair<uint32_t, uint32_t>, std::string>& reflectedNames)
{
    GLLinkPlan plan;
    // The set index is the position in the pipeline layout. A number carried on the desc would be a
    // second answer to the same question, and the one a caller can forget to write.
    for (std::size_t setIndex = 0; setIndex < sets.size(); ++setIndex) {
        const uint32_t                 set       = static_cast<uint32_t>(setIndex);
        const DescriptorSetLayoutDesc& setLayout = sets[setIndex];
        for (const DescriptorSetLayoutBinding& binding : setLayout.bindings) {
            // A storage block needs GL 4.3 and a standalone sampler has no GLSL symbol to point at.
            // Both are refused here rather than at the first draw, so a pipeline that cannot work
            // never reports built -- and the type is checked before the name, because an unmapped
            // type is a fact about the layout, not about what this program happens to read.
            const bool isBuffer = binding.descriptorType == EPipelineDescriptorType::UniformBuffer ||
                                  binding.descriptorType == EPipelineDescriptorType::UniformBufferDynamic;
            const bool isTexture = binding.descriptorType == EPipelineDescriptorType::CombinedImageSampler ||
                                   binding.descriptorType == EPipelineDescriptorType::SampledImage;
            if (!isBuffer && !isTexture) {
                plan.refusal = std::format("set {} binding {} has descriptor type {}, which this backend "
                                           "has no mapping for",
                                           set,
                                           binding.binding,
                                           static_cast<int>(binding.descriptorType));
                return plan;
            }

            // The name GL points a block or sampler at is the shader's own symbol: the layout may
            // repeat it, but the module's reflection is what cannot drift from the module.
            //
            // Neither means this program does not use the binding. A layout is a superset of what
            // any one program reads -- a material set carries bindings another pass consumes -- so
            // an unused one is skipped, not refused. A name the program does not have is refused
            // in linkBindings, which is the step that can tell.
            const std::string* name = &binding.name;
            if (name->empty()) {
                const auto reflected = reflectedNames.find({set, binding.binding});
                if (reflected == reflectedNames.end()) {
                    continue;
                }
                name = &reflected->second;
            }

            const uint32_t count = std::max(binding.descriptorCount, 1u);
            if (isBuffer) {
                plan.buffers.push_back(GLLinkBinding{set, binding.binding, count, *name});
            }
            else {
                plan.textures.push_back(GLLinkBinding{set, binding.binding, count, *name});
            }
        }
    }
    return plan;
}

bool GLGraphicsPipeline::declareBindings()
{
    GLLinkPlan                                 plan;
    const std::vector<DescriptorSetLayoutDesc>* layouts = nullptr;
    if (const auto* layout = dynamic_cast<const GLPipelineLayout*>(_ci.pipelineLayout); layout != nullptr) {
        plan    = glPlanBindings(layout->descriptorSetLayouts(), _reflectedNames);
        layouts = &layout->descriptorSetLayouts();
    }
    if (!plan.refusal.empty()) {
        return refuseBuild(plan.refusal);
    }

    const auto byAddress = [](const GLLinkBinding& lhs, const GLLinkBinding& rhs)
    {
        return lhs.set < rhs.set || (lhs.set == rhs.set && lhs.binding < rhs.binding);
    };
    std::ranges::sort(plan.buffers, byAddress);
    std::ranges::sort(plan.textures, byAddress);

    // Where each binding's elements live in its set's flat descriptor array. Baked here, once:
    // a draw indexes that array with the answer instead of searching for the binding.
    const auto flatBaseOf = [layouts](uint32_t set, uint32_t binding) -> uint32_t {
        if (layouts == nullptr || set >= layouts->size()) {
            return kAbsentBinding;
        }
        return glFlatBindingBase((*layouts)[set], binding);
    };

    // Rank, not the declared binding number: the point has to be dense and small because
    // the device has a limited number of them (GL_MAX_UNIFORM_BUFFER_BINDINGS).
    uint32_t point = 0;
    for (const GLLinkBinding& declared : plan.buffers) {
        const uint32_t flatBase = flatBaseOf(declared.set, declared.binding);
        if (flatBase == kAbsentBinding) {
            return refuseBuild(std::format("binding '{}' (set {} binding {}) is not declared by the pipeline layout",
                                           declared.name,
                                           declared.set,
                                           declared.binding));
        }
        _bufferBindings.push_back(GLBufferBinding{.set      = declared.set,
                                                  .binding  = declared.binding,
                                                  .count    = declared.count,
                                                  .point    = point,
                                                  .flatBase = flatBase,
                                                  .name     = declared.name});
        point += declared.count;
    }
    uint32_t unit = 0;
    for (const GLLinkBinding& declared : plan.textures) {
        const uint32_t flatBase = flatBaseOf(declared.set, declared.binding);
        if (flatBase == kAbsentBinding) {
            return refuseBuild(std::format("binding '{}' (set {} binding {}) is not declared by the pipeline layout",
                                           declared.name,
                                           declared.set,
                                           declared.binding));
        }
        _textureBindings.push_back(GLTextureBinding{.set      = declared.set,
                                                    .binding  = declared.binding,
                                                    .count    = declared.count,
                                                    .unit     = unit,
                                                    .flatBase = flatBase,
                                                    .name     = declared.name});
        unit += declared.count;
    }
    return true;
}

namespace
{

/// Writes one push-constant member's bytes into its uniform. The setter follows the TRANSLATOR's
/// description (kind, component count, and whether the matrix is row-major), not the GLSL struct:
/// a member's bytes are laid out by the SPIR-V push layout, and the two layouts have nothing in
/// common beyond the values. False for a shape without a setter -- resolvePushMembers() refuses
/// those at link, so this is the last line rather than the first.
bool uploadPushMember(GLint location, const gl::glslgen::PushUniform& member, const void* source)
{
    const auto* floats = static_cast<const float*>(source);
    const auto* ints   = static_cast<const GLint*>(source);
    const auto* uints  = static_cast<const GLuint*>(source);
    if (member.arrayCount > 0) {
        // Slang's std430 matrix wrapper becomes an array of vec4 columns in the generated GLSL.
        // glUniformMatrix* expects a matrix uniform; the location names the array's first element.
        if (member.kind != gl::glslgen::EScalarKind::Float || member.components != 4)
            return false;
        glUniform4fv(location, static_cast<GLsizei>(member.arrayCount), floats);
        return true;
    }
    if (member.columns > 1) {
        // The recorder's push-constant bytes are column-major: every mirror on this path is a
        // glm::mat4. SPIR-V's RowMajor decoration describes the shader's declared block layout,
        // not those bytes, so asking GL to transpose them applies the layout a second time and
        // transposes every model matrix -- panels scale across the screen and terrain loses its
        // lighting. The uniform is a plain mat4, whose storage is column-major as well.
        switch (member.columns) {
        case 2: glUniformMatrix2fv(location, 1, GL_FALSE, floats); return true;
        case 3: glUniformMatrix3fv(location, 1, GL_FALSE, floats); return true;
        case 4: glUniformMatrix4fv(location, 1, GL_FALSE, floats); return true;
        default: return false;
        }
    }
    switch (member.kind) {
    case gl::glslgen::EScalarKind::Float:
        switch (member.components) {
        case 1: glUniform1fv(location, 1, floats); return true;
        case 2: glUniform2fv(location, 1, floats); return true;
        case 3: glUniform3fv(location, 1, floats); return true;
        case 4: glUniform4fv(location, 1, floats); return true;
        default: return false;
        }
    case gl::glslgen::EScalarKind::Int:
    case gl::glslgen::EScalarKind::Bool: // a bool uniform takes an int; the bytes are a 0/1 word
        switch (member.components) {
        case 1: glUniform1iv(location, 1, ints); return true;
        case 2: glUniform2iv(location, 1, ints); return true;
        case 3: glUniform3iv(location, 1, ints); return true;
        case 4: glUniform4iv(location, 1, ints); return true;
        default: return false;
        }
    case gl::glslgen::EScalarKind::Uint:
        switch (member.components) {
        case 1: glUniform1uiv(location, 1, uints); return true;
        case 2: glUniform2uiv(location, 1, uints); return true;
        case 3: glUniform3uiv(location, 1, uints); return true;
        case 4: glUniform4uiv(location, 1, uints); return true;
        default: return false;
        }
    }
    return false;
}

} // namespace

bool GLGraphicsPipeline::resolvePushMembers()
{
    if (_pushMembers.empty()) {
        return true;
    }
    const auto* layout = dynamic_cast<const GLPipelineLayout*>(_ci.pipelineLayout);
    for (GLPushMember& target : _pushMembers) {
        const gl::glslgen::PushUniform& member = target.member;
        if (member.columns > 1 && member.columns != member.components) {
            // The square setters are the only ones this backend can pick without a second shape
            // table; a 2x3 says so by name instead of uploading the wrong nine floats.
            return refuseBuild(std::format("push-constant member '{}' is a {}x{} matrix; only square matrices have "
                                           "a uniform this backend maps",
                                           member.name,
                                           member.columns,
                                           member.components));
        }
        if (layout == nullptr) {
            return refuseBuild(std::format("the program declares push-constant member '{}' but its create info names "
                                           "no GL pipeline layout",
                                           member.name));
        }
        bool declared = false;
        for (const PushConstantRange& range : layout->pushConstants()) {
            if ((static_cast<uint32_t>(range.stageFlags) & target.stageMask) == 0) {
                continue;
            }
            if (member.offset >= range.offset && member.offset + member.bytes <= range.offset + range.size) {
                declared = true;
                break;
            }
        }
        if (!declared) {
            return refuseBuild(std::format("push-constant member '{}' [{}, {}) is not inside any range the pipeline "
                                           "layout declares for its stage",
                                           member.name,
                                           member.offset,
                                           member.offset + member.bytes));
        }
        target.location = glGetUniformLocation(_program, member.uniform.c_str());
        if (target.location < 0) {
            // A member the linked program does not reference is not an error: GL reports an
            // inactive uniform as -1, and there is nothing to upload for it.
            YA_CORE_TRACE("GL pipeline '{}': push-constant member '{}' is inactive in this program", _label, member.name);
        }
    }
    return true;
}

bool GLGraphicsPipeline::applyPushConstants(EShaderStage::T stages, uint32_t offset, uint32_t size, const void* data)
{
    if (_program == 0 || data == nullptr || size == 0) {
        return _program != 0;
    }
    const auto* bytes = static_cast<const uint8_t*>(data);
    const uint32_t end = offset + size;
    for (const GLPushMember& target : _pushMembers) {
        if ((target.stageMask & stages) == 0 || target.location < 0) {
            continue;
        }
        const gl::glslgen::PushUniform& member     = target.member;
        const uint32_t                  memberEnd  = member.offset + member.bytes;
        if (memberEnd <= offset || member.offset >= end) {
            continue; // this call does not name it; it keeps the value it had
        }
        if (member.offset < offset || memberEnd > end) {
            // A range that starts or ends inside a member has no setter: half a value would leave
            // the other half stale, which is exactly the silent substitution this backend refuses.
            YA_CORE_ERROR("GL pipeline '{}': push-constant range [{}, {}) splits member '{}' [{}, {})",
                          _label,
                          offset,
                          end,
                          member.name,
                          member.offset,
                          memberEnd);
            return false;
        }
        if (!uploadPushMember(target.location, member, bytes + (member.offset - offset))) {
            YA_CORE_ERROR("GL pipeline '{}': push-constant member '{}' has no uniform setter for its shape",
                          _label,
                          member.name);
            return false;
        }
    }
    return true;
}

bool GLGraphicsPipeline::linkBindings()
{
    if (_program == 0) {
        return false;
    }
    GLint maxBlocks = 0;
    GLint maxUnits  = 0;
    glGetIntegerv(GL_MAX_UNIFORM_BUFFER_BINDINGS, &maxBlocks);
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &maxUnits);

    for (const GLBufferBinding& binding : _bufferBindings) {
        const std::string firstName = std::format("{}[0]", binding.name);
        // An array of blocks is addressed as "name[0]"; a plain one as "name".
        GLuint index = glGetUniformBlockIndex(_program, binding.name.c_str());
        if (index == GL_INVALID_INDEX) {
            index = glGetUniformBlockIndex(_program, firstName.c_str());
        }
        if (index == GL_INVALID_INDEX) {
            return refuseBuild(std::format("uniform block '{}' (set {} binding {}) is not in the linked program",
                                           binding.name,
                                           binding.set,
                                           binding.binding));
        }
        for (uint32_t element = 0; element < binding.count; ++element) {
            const GLuint point = binding.point + element;
            if (point >= static_cast<GLuint>(maxBlocks)) {
                YA_CORE_ERROR("GL pipeline '{}': uniform block point {} exceeds the device's {}", _label, point, maxBlocks);
                return false;
            }
            glUniformBlockBinding(_program, index + element, point);
        }
    }

    for (const GLTextureBinding& binding : _textureBindings) {
        const std::string firstName = std::format("{}[0]", binding.name);
        GLint             location  = glGetUniformLocation(_program, binding.name.c_str());
        if (location < 0) {
            location = glGetUniformLocation(_program, firstName.c_str());
        }
        if (location < 0) {
            // The program's own sampler names travel with the refusal: a name the layout invented
            // and a name the module spells differently are one line apart, and only the module's
            // names say which of the two is wrong.
            std::string declared;
            GLint       uniformCount = 0;
            glGetProgramiv(_program, GL_ACTIVE_UNIFORMS, &uniformCount);
            for (GLint uniform = 0; uniform < uniformCount; ++uniform) {
                GLchar name[128] = {};
                GLenum type      = 0;
                GLint  size      = 0;
                glGetActiveUniform(_program, static_cast<GLuint>(uniform), sizeof(name), nullptr, &size, &type, name);
                if (type != GL_SAMPLER_2D && type != GL_SAMPLER_2D_ARRAY && type != GL_SAMPLER_CUBE && type != GL_SAMPLER_CUBE_MAP_ARRAY) {
                    continue;
                }
                declared += declared.empty() ? name : std::format(", {}", name);
            }
            return refuseBuild(std::format("sampler '{}' (set {} binding {}) is not in the linked program (its "
                                           "samplers are: {})",
                                           binding.name,
                                           binding.set,
                                           binding.binding,
                                           declared.empty() ? std::string("<none>") : declared));
        }
        if (binding.unit + binding.count > static_cast<GLuint>(maxUnits)) {
            YA_CORE_ERROR("GL pipeline '{}': texture units {}..{} exceed the device's {}", _label, binding.unit, binding.unit + binding.count - 1, maxUnits);
            return false;
        }
        std::vector<GLint> units(binding.count);
        for (uint32_t element = 0; element < binding.count; ++element) {
            units[element] = static_cast<GLint>(binding.unit + element);
        }
        // glUniform* writes into whichever program is current, and at this point this one is not: the
        // call raised GL_INVALID_OPERATION and left every sampler at its default unit, so the units
        // were never assigned. Make it current for the write and put the previous program back through
        // the state cache, which is what every later call believes is current.
        GLState&     state    = _render->state();
        const GLuint previous = state.program();
        state.useProgram(_program);
        glUniform1iv(location, static_cast<GLsizei>(binding.count), units.data());
        YA_GL_PROBE("GLPipeline.samplerUnits");
        state.useProgram(previous);
    }
    // The push-constant members join the same step: their locations exist only once the program has
    // linked, and a member the program does not expose has to fail the link rather than a draw.
    return resolvePushMembers();
}

std::shared_ptr<GLGraphicsPipeline> GLGraphicsPipeline::createFromDesc(IRender*                          render,
                                                                       const GraphicsPipelineCreateInfo& ci,
                                                                       gl::FProgramFailure*              failure)
{
    std::shared_ptr<GLGraphicsPipeline> pipeline(new GLGraphicsPipeline(render));
    pipeline->_ci = ci;
    FTranslated translated;
    if (!pipeline->sourceFromDesc(pipeline->effectiveShaderDesc(), translated, failure)) {
        return nullptr;
    }
    if (!pipeline->build(translated.source)) {
        // build() recorded the site's own verdict -- a compile the driver rejected and a binding this
        // target has no mapping for are different facts -- so it is the one reported, not a summary.
        const gl::FProgramFailure rejected = pipeline->_lastFailure.code == gl::EProgramFailure::None
                                                 ? gl::FProgramFailure{.code   = gl::EProgramFailure::CompileError,
                                                                       .label  = translated.source.label,
                                                                       .detail = "the context rejected the translated GLSL (see the compile log above)"}
                                                 : pipeline->_lastFailure;
        if (failure != nullptr) {
            *failure = rejected;
        }
        pipeline->reportFailure(rejected);
        return nullptr;
    }
    // The key describes a program, so it is published only once that program exists: a failed
    // build leaves no identity behind for a cache to key a missing program on.
    pipeline->_programKey       = std::move(translated.programKey);
    pipeline->_moduleGeneration = translated.moduleGeneration;
    return pipeline;
}

bool GLGraphicsPipeline::reportFailure(const gl::FProgramFailure& failure) const
{
    _lastFailure = failure;
    YA_CORE_ERROR("GL program '{}': {} -- {}", failure.label, gl::programFailureName(failure.code), failure.detail);
    return false;
}

ShaderDesc GLGraphicsPipeline::effectiveShaderDesc() const
{
    // What this context builds may differ from what the description names: a compatible device has no
    // storage buffers, so a skinned module reads its palette as texels instead. Every key this
    // pipeline derives -- module, cache, program -- has to be the effective description's, or a hot
    // reload would look up a key nothing was stored under.
    ShaderDesc desc = _ci.shaderDesc;
    if (_render != nullptr && !_render->getCapabilities().storageBuffer) {
        desc.defines.push_back("YA_SKINNING_TEXTURE 1");
    }
    // A GL-only module. The value is a cache ABI tag, not a number the shader reads: bump it when
    // the translator changes how it writes clip space, so a disk-cached SPIR-V module cannot keep
    // the previous convention.
    desc.defines.push_back("YA_GL 2");
    return desc;
}

bool GLGraphicsPipeline::sourceFromDesc(const ShaderDesc& desc, FTranslated& translated,
                                        gl::FProgramFailure* failure)
{
    translated   = {};
    _lastFailure = {};

    GLProgramSource& source = translated.source;
    source.label            = desc.cacheKey();
    if (source.label.empty()) {
        source.label = _label.empty() ? std::string("unnamed") : _label;
    }

    const auto fail = [&](gl::EProgramFailure code, std::string detail)
    {
        const gl::FProgramFailure out{.code = code, .label = source.label, .detail = std::move(detail)};
        if (failure != nullptr) {
            *failure = out;
        }
        return reportFailure(out);
    };

    // Which GLSL this context compiles is a device fact, so the pipeline asks the device instead of
    // carrying a copy of the answer.
    if (_render == nullptr) {
        return fail(gl::EProgramFailure::MissingDialect,
                    "no GL device, so which GLSL dialect and version to write for is unknown");
    }
    const std::shared_ptr<ShaderStorage> storage = _render->getShaderStorage();
    if (storage == nullptr) {
        return fail(gl::EProgramFailure::CompileError,
                    "no shader storage is injected, so the shader description cannot be loaded");
    }

    // Read before the load: a generation read afterwards would claim the program was built from a
    // module that replaced this one while it was loading. Kept on the way out even when the
    // translation fails, so a failed attempt is still one attempt per change.
    const uint64_t generation   = storage->generation();
    translated.moduleGeneration = generation;

    std::shared_ptr<const ShaderStorage::stage2spirv_t> stages;
    try {
        stages = storage->getOrLoad(desc);
    }
    catch (const std::exception& error) {
        return fail(gl::EProgramFailure::CompileError, std::format("loading the module failed: {}", error.what()));
    }
    if (stages == nullptr) {
        return fail(gl::EProgramFailure::CompileError, "the module loader returned nothing and no reason");
    }

    // The compatible pipeline links a vertex and a fragment stage, and nothing else. A module that
    // also carries a geometry stage has two interfaces at one location (vertex->geometry, and
    // geometry->fragment), so building the outer two alone is not a smaller version of it: it is a
    // program whose varyings disagree wherever the two interfaces spell the location differently.
    // Named here, while the module's stages are in hand, instead of surfacing as a link error about
    // 'ya_varying_l2' -- which names a variable and nothing that could be done about it.
    for (const auto& [stage, spirv] : *stages) {
        (void)spirv;
        if (stage != EShaderStage::Vertex && stage != EShaderStage::Fragment) {
            return fail(gl::EProgramFailure::RefusedCapability,
                        std::format("the module carries a {} stage; the compatible pipeline links a vertex and a "
                                    "fragment stage only, and the stages in between are what spell the varyings",
                                    EShaderStage::toString(stage)));
        }
    }

    const gl::EGlslDialect dialect = _render->glslDialect();
    const uint32_t         version = _render->glslVersion();

    gl::glslgen::Request request;
    request.dialect = dialect == gl::EGlslDialect::Es ? gl::glslgen::EDialect::Es : gl::glslgen::EDialect::Desktop;
    // The program has to compile for THIS context, not a range of them: pinning the floor and the
    // ceiling to what the device answers is what turns a request for GLSL 460 on a 410 context into a
    // refusal naming both numbers, instead of text the driver rejects at line 1.
    request.minVersion = version;
    request.maxVersion = version;
    for (const EShaderStage::T stage : {EShaderStage::Vertex, EShaderStage::Fragment}) {
        const auto found = stages->find(stage);
        if (found == stages->end()) {
            return fail(gl::EProgramFailure::MissingEntry,
                        std::format("the module carries no {} stage", EShaderStage::toString(stage)));
        }
        request.stages.push_back(gl::glslgen::StageInput{.stage = stage, .spirv = found->second});
    }

    const gl::glslgen::Result generated = gl::glslgen::generate(request);
    if (!generated.ok()) {
        const gl::glslgen::Failure& refusal = generated.failures.front();
        return fail(failureFor(refusal.code), refusal.detail);
    }

    for (const gl::glslgen::StageResult& translated : generated.stages) {
        if (translated.stage == EShaderStage::Vertex) {
            source.vertexGLSL = translated.source;
        }
        else if (translated.stage == EShaderStage::Fragment) {
            source.fragmentGLSL = translated.source;
        }
    }
    if (source.vertexGLSL.empty() || source.fragmentGLSL.empty()) {
        return fail(gl::EProgramFailure::MissingEntry, "the translator returned no vertex or no fragment source");
    }

    // The translator's reflection is what names the uniforms the sink has to write, so it travels
    // with the source: a program that failed to link publishes no members, and the next successful
    // one replaces the table wholesale (sourceFromDesc clears it first).
    _pushMembers.clear();
    _reflectedNames.clear();
    for (const gl::glslgen::StageResult& stageResult : generated.stages) {
        for (const gl::glslgen::BufferBinding& buffer : stageResult.reflection.buffers) {
            _reflectedNames.try_emplace({buffer.set, buffer.binding}, buffer.name);
        }
        for (const gl::glslgen::TextureBinding& texture : stageResult.reflection.textures) {
            _reflectedNames.try_emplace({texture.set, texture.binding}, texture.name);
        }
        for (const gl::glslgen::PushUniform& member : stageResult.reflection.push) {
            const auto existing = std::ranges::find_if(
                _pushMembers, [&member](const GLPushMember& known) { return known.member.name == member.name; });
            if (existing != _pushMembers.end()) {
                // The same uniform in both stages is one location after linking; the mask is what
                // keeps a vertex-only recorder call from writing a fragment-only member.
                existing->stageMask |= static_cast<uint8_t>(member.stage);
                continue;
            }
            _pushMembers.push_back(GLPushMember{.member     = member,
                                                .location   = -1,
                                                .stageMask  = static_cast<uint8_t>(member.stage)});
        }
    }

    translated.programKey = programKeyOf(desc, *stages, dialect, version);
    return true;
}

bool GLGraphicsPipeline::recreate(const GraphicsPipelineCreateInfo& ci)
{
    // One attempt per change: the rebuild is reported once instead of every frame.
    clearDirty();
    _ci = ci;

    // The interface factory builds a pipeline before any layout exists, so the layout
    // a program binds uniforms against is the one the create info names.
    if (ci.pipelineLayout != nullptr && dynamic_cast<GLPipelineLayout*>(ci.pipelineLayout) == nullptr) {
        YA_CORE_ERROR("GL pipeline '{}': the create info names a non-GL pipeline layout", _label);
        return false;
    }

    FTranslated translated;
    if (!sourceFromDesc(effectiveShaderDesc(), translated, nullptr)) {
        // The generation moves even though the program does not: the rebuild of an edit the target
        // refuses is reported once, not every frame the file stays that way. The last program that
        // did link is still the one drawing.
        _moduleGeneration = translated.moduleGeneration;
        return false;
    }
    if (!build(translated.source)) {
        _moduleGeneration = translated.moduleGeneration;
        // build() released the program before the link failed, so nothing is left to name -- but the
        // reason is: a rebuild that stops drawing without saying why is the one failure a caller
        // cannot act on.
        reportFailure(_lastFailure);
        _programKey.clear();
        return false;
    }
    _programKey       = std::move(translated.programKey);
    _moduleGeneration = translated.moduleGeneration;
    return true;
}

void GLGraphicsPipeline::updateDesc(GraphicsPipelineCreateInfo ci)
{
    // GL applies fixed-function state at bind, so only a changed shader needs a new
    // program. The rebuild is deferred to beginFrame, where a refusal has one place
    // to be reported.
    if (_ci.shaderDesc.cacheKey() != ci.shaderDesc.cacheKey() || _ci.pipelineLayout != ci.pipelineLayout) {
        markDirty();
    }
    _ci = std::move(ci);
}

void GLGraphicsPipeline::beginFrame()
{
    // An edited shader arrives without a callback: the storage replaces the module, and the
    // program that was built from the old one has to be rebuilt here, on the frame that owns the
    // GL context, not on whatever thread edited the file.
    if (moduleChanged()) {
        markDirty();
    }
    if (!isDirty()) {
        return;
    }
    (void)recreate(_ci);
}

bool GLGraphicsPipeline::moduleChanged()
{
    // Only a program built from a description has a module behind it: a caller-supplied source is
    // text that no file edit can reach.
    if (_render == nullptr || _ci.shaderDesc.cacheKey().empty()) {
        return false;
    }
    const ShaderDesc desc = effectiveShaderDesc();
    const std::shared_ptr<ShaderStorage> storage = _render->getShaderStorage();
    if (storage == nullptr) {
        return false;
    }
    const uint64_t generation = storage->generation();
    if (generation == _moduleGeneration) {
        return false;
    }

    // Something in the storage was recompiled. Often it was another description, and this program
    // is already right: compare the module it was built from with the one this description loads to
    // now -- identical SPIR-V means an identical program, so only the generation moves.
    const std::shared_ptr<const ShaderStorage::stage2spirv_t> module = storage->getCache(desc.cacheKey());
    if (module == nullptr) {
        // The entry is gone, not replaced; the program built from it stays valid.
        _moduleGeneration = generation;
        return false;
    }
    const std::string key = programKeyOf(desc, *module, _render->glslDialect(), _render->glslVersion());
    if (key == _programKey) {
        _moduleGeneration = generation;
        return false;
    }
    return true;
}

void* GLGraphicsPipeline::getHandle() const
{
    return reinterpret_cast<void*>(static_cast<uintptr_t>(_program));
}

void GLGraphicsPipeline::bind(CommandBufferHandle commandBuffer)
{
    (void)commandBuffer;
    if (_render == nullptr) {
        return;
    }
    GLState& state = _render->state();
    if (_program == 0 || _vao == 0) {
        // A pipeline that never built has nothing to bind, and leaving the previous
        // program current would draw with the wrong shader. Unbinding means the
        // following draws issue nothing, which is what a failed build should look
        // like.
        state.useProgram(0);
        return;
    }
    state.useProgram(_program);
    state.useVertexArray(_vao);

    const RasterizationState& raster = _ci.rasterizationState;
    // The descriptor's winding is stated for the 3D scene viewport, which is not flipped.
    // A screen-space viewport that does flip is handled by the sink after this bind (see
    // applyFrontFaceForViewport); keeping the natural mapping here is what makes the two
    // cases separable.
    glFrontFace(raster.frontFace == EFrontFaceType::CounterClockWise ? GL_CCW : GL_CW);

    switch (raster.cullMode) {
    case ECullMode::None: glDisable(GL_CULL_FACE); break;
    case ECullMode::Front:
        glEnable(GL_CULL_FACE);
        glCullFace(GL_FRONT);
        break;
    case ECullMode::Back:
        glEnable(GL_CULL_FACE);
        glCullFace(GL_BACK);
        break;
    case ECullMode::FrontAndBack:
        glEnable(GL_CULL_FACE);
        glCullFace(GL_FRONT_AND_BACK);
        break;
    }

    if (gl::polygonMode) {
        switch (raster.polygonMode) {
        case EPolygonMode::Fill:  gl::polygonMode(GL_FRONT_AND_BACK, GL_FILL); break;
        case EPolygonMode::Line:  gl::polygonMode(GL_FRONT_AND_BACK, GL_LINE); break;
        case EPolygonMode::Point: gl::polygonMode(GL_FRONT_AND_BACK, GL_POINT); break;
        }
    }
    else if (raster.polygonMode != EPolygonMode::Fill && !_warnedPolygonMode) {
        _warnedPolygonMode = true;
        YA_CORE_WARN("GL pipeline '{}': polygon mode {} has no GLES entry point; filling instead",
                     _label, static_cast<int>(raster.polygonMode));
    }

    // Depth bias is polygon offset in GL. The clamp has no GL equivalent and Vulkan
    // only clamps the fragment depth it produces, which no fixed polygon offset can
    // express.
    if (raster.bDepthBiasEnable) {
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(raster.depthBiasSlopeFactor, raster.depthBiasConstantFactor);
    }
    else {
        glDisable(GL_POLYGON_OFFSET_FILL);
    }

    const DepthStencilState& depth = _ci.depthStencilState;
    if (depth.bDepthTestEnable) {
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(compareOp(depth.depthCompareOp));
    }
    else {
        glDisable(GL_DEPTH_TEST);
    }
    glDepthMask(depth.bDepthWriteEnable ? GL_TRUE : GL_FALSE);
    if (depth.bStencilTestEnable) {
        // Named, not silent: a stencil-enabled descriptor that renders without
        // stencil looks like a modelling mistake in whatever used the stencil.
        gl::reportUnimplemented("GL pipeline: stencil test and stencil operations");
    }

    // Reset first: the branches below only re-enable what this descriptor asks for,
    // so leftover blend state cannot leak from the previously bound pipeline.
    glDisable(GL_BLEND);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

    const auto& attachments = _ci.colorBlendState.attachments;
    if (attachments.empty()) {
        return;
    }

    // Does every attachment want the SAME blend state? Asked first because the
    // non-indexed calls apply to every attachment, and that common case is what
    // ES 3.0 / WebGL2 can express at all: glEnablei / glBlendFuncSeparatei /
    // glColorMaski are GL 4.0 / ES 3.2.
    bool bUniformState = true;
    for (std::size_t index = 1; index < attachments.size() && bUniformState; ++index) {
        const ColorBlendAttachmentState& first = attachments[0];
        const ColorBlendAttachmentState& other = attachments[index];
        bUniformState                          = first.bBlendEnable == other.bBlendEnable &&
                                                 (!first.bBlendEnable ||
                                                  (first.srcColorBlendFactor == other.srcColorBlendFactor &&
                                                   first.dstColorBlendFactor == other.dstColorBlendFactor &&
                                                   first.srcAlphaBlendFactor == other.srcAlphaBlendFactor &&
                                                   first.dstAlphaBlendFactor == other.dstAlphaBlendFactor &&
                                                   first.colorBlendOp == other.colorBlendOp && first.alphaBlendOp == other.alphaBlendOp)) &&
                                                 first.colorWriteMask == other.colorWriteMask;
    }
    if (!bUniformState) {
        // Refused with the remedy attached, so the caller can act instead of reading
        // a bare refusal.
        gl::reportUnimplemented(
            "GL pipeline: independent per-attachment blend/color-mask state needs GL 4.0 / ES 3.2; make the "
            "attachments share blend state, or move the difference into the shader");
        return;
    }

    const ColorBlendAttachmentState& shared = attachments[0];
    if (shared.bBlendEnable) {
        glEnable(GL_BLEND);
        glBlendFuncSeparate(blendFactor(shared.srcColorBlendFactor), blendFactor(shared.dstColorBlendFactor), blendFactor(shared.srcAlphaBlendFactor), blendFactor(shared.dstAlphaBlendFactor));
        glBlendEquationSeparate(blendOperation(shared.colorBlendOp), blendOperation(shared.alphaBlendOp));
    }
    glColorMask((shared.colorWriteMask & EColorComponent::R) != 0, (shared.colorWriteMask & EColorComponent::G) != 0, (shared.colorWriteMask & EColorComponent::B) != 0, (shared.colorWriteMask & EColorComponent::A) != 0);
}

} // namespace ya

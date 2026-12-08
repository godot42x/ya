#include "RHI/ShaderGLSL/Generator.h"

#include <spirv_cross/spirv_cross_util.hpp>
#include <spirv_cross/spirv_glsl.hpp>

#include <array>
#include <cstring>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ya::gl::glslgen
{
namespace
{

constexpr uint32_t kSpirvMagic = 0x07230203u;

// SPIR-V instruction opcodes this module has to understand (only the BaseVertex
// zeroing touches the word stream; everything else is the library's job).
constexpr uint16_t kOpName            = 5;
constexpr uint16_t kOpEntryPoint      = 15;
constexpr uint16_t kOpConstant        = 43;
constexpr uint16_t kOpFunction        = 54;
constexpr uint16_t kOpVariable        = 59;
constexpr uint16_t kOpLoad            = 61;
constexpr uint16_t kOpDecorate        = 71;
constexpr uint16_t kOpCopyObject      = 83;
constexpr uint32_t kDecorationBuiltIn = 11;
// SPV_KHR_shader_draw_parameters: the two builtins carrying a draw's base offset.
constexpr uint32_t kBaseVertex   = 4424;
constexpr uint32_t kBaseInstance = 4425;

constexpr uint32_t kEsVersion = 300;
// The desktop core-profile ladder. Only rungs a device can actually be asked for
// are here; the version the caller allows is selected from this list.
constexpr uint32_t kDesktopLadder[] = {330, 400, 410, 420, 430, 440, 450, 460};

constexpr const char* kCombinedPrefix  = "SPIRV_Cross_Combined";
constexpr const char* kViewportUniform = "ya_rhi_viewportYSign";

struct Instruction
{
    size_t   offset;
    uint32_t wordCount;
    uint16_t opcode;
};

std::vector<Instruction> parseInstructions(const std::vector<uint32_t>& words)
{
    std::vector<Instruction> instructions;
    for (size_t offset = 5; offset < words.size();) {
        const uint32_t count = words[offset] >> 16;
        if (count == 0 || offset + count > words.size())
            break;
        instructions.push_back({offset, count, static_cast<uint16_t>(words[offset] & 0xFFFFu)});
        offset += count;
    }
    return instructions;
}

/// Index of the first interface-variable word of an OpEntryPoint.
/// Layout: [op, execution model, entry point id, name (nul-terminated, padded to
/// whole words), interface ids...].
size_t entryPointInterfaceOffset(const std::vector<uint32_t>& words, size_t offset, uint32_t count)
{
    for (size_t cursor = offset + 3; cursor < offset + count; ++cursor) {
        const uint32_t word = words[cursor];
        if ((word & 0xFFu) == 0 || (word & 0xFF00u) == 0 || (word & 0xFF0000u) == 0 || (word & 0xFF000000u) == 0)
            return cursor + 1;
    }
    return offset + count;
}

/// Replace every read of BaseVertex / BaseInstance with the constant 0, in place.
///
/// Vulkan's gl_VertexIndex is the vertex id PLUS the draw's base vertex, so Slang
/// (a Vulkan target) emits a BaseVertex read for SV_VertexID. GL has no such
/// concept -- gl_VertexID already includes the draw's start -- and spirv-cross
/// refuses the builtin for the ES profile outright. This engine never uses a
/// non-zero base vertex, so substituting 0 is exact. The LOAD ITSELF is rewritten
/// (OpLoad -> OpCopyObject of a zero constant) rather than blanket-substituting
/// operands, which would also hit decoration literals such as Location == 30.
bool zeroDrawParameters(std::vector<uint32_t>& words)
{
    if (words.size() < 5 || words[0] != kSpirvMagic)
        return false;

    const std::vector<Instruction> instructions = parseInstructions(words);

    std::unordered_set<uint32_t> baseIds;
    for (const Instruction& ins : instructions)
        if (ins.opcode == kOpDecorate && ins.wordCount >= 4 && words[ins.offset + 2] == kDecorationBuiltIn && (words[ins.offset + 3] == kBaseVertex || words[ins.offset + 3] == kBaseInstance))
            baseIds.insert(words[ins.offset + 1]);
    if (baseIds.empty())
        return false;

    std::unordered_set<size_t>                                dropped;
    std::unordered_map<size_t, std::pair<uint32_t, uint32_t>> loads; // offset -> (result type, result id)
    for (const Instruction& ins : instructions) {
        const uint32_t target = ins.wordCount >= 2 ? words[ins.offset + 1] : 0;
        if ((ins.opcode == kOpName || ins.opcode == kOpDecorate) && baseIds.count(target))
            dropped.insert(ins.offset);
        else if (ins.opcode == kOpVariable && ins.wordCount >= 3 && baseIds.count(words[ins.offset + 2]))
            dropped.insert(ins.offset);
        else if (ins.opcode == kOpLoad && ins.wordCount >= 4 && baseIds.count(words[ins.offset + 3]))
            loads.emplace(ins.offset, std::make_pair(words[ins.offset + 1], words[ins.offset + 2]));
    }
    if (loads.empty())
        return false;

    std::unordered_map<uint32_t, uint32_t> zeroOfType; // type id -> constant id
    for (const Instruction& ins : instructions)
        if (ins.opcode == kOpConstant && ins.wordCount >= 4 && words[ins.offset + 3] == 0)
            zeroOfType.emplace(words[ins.offset + 1], words[ins.offset + 2]);

    uint32_t                             bound = words[3];
    std::vector<std::array<uint32_t, 4>> added;
    for (const Instruction& ins : instructions) {
        if (ins.opcode != kOpLoad || !loads.count(ins.offset))
            continue;
        const uint32_t typeId = loads[ins.offset].first;
        if (zeroOfType.count(typeId))
            continue;
        zeroOfType.emplace(typeId, bound);
        added.push_back({(4u << 16) | kOpConstant, typeId, bound, 0u});
        ++bound;
    }

    std::vector<uint32_t> out(words.begin(), words.begin() + 5);
    out[3]        = bound;
    bool inserted = false;
    for (const Instruction& ins : instructions) {
        if (ins.opcode == kOpFunction && !inserted) {
            for (const auto& constant : added)
                out.insert(out.end(), constant.begin(), constant.end());
            inserted = true;
        }
        if (dropped.count(ins.offset))
            continue;
        const auto load = loads.find(ins.offset);
        if (load != loads.end()) {
            out.push_back((4u << 16) | kOpCopyObject);
            out.push_back(load->second.first);
            out.push_back(load->second.second);
            out.push_back(zeroOfType[load->second.first]);
            continue;
        }
        std::vector<uint32_t> chunk(words.begin() + ins.offset, words.begin() + ins.offset + ins.wordCount);
        if (ins.opcode == kOpEntryPoint) {
            // The interface list still names the dropped variables; a forward
            // reference to a definition that no longer exists is invalid.
            const size_t          interfaceBegin = entryPointInterfaceOffset(words, ins.offset, ins.wordCount) - ins.offset;
            std::vector<uint32_t> trimmed(chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(interfaceBegin));
            for (size_t w = interfaceBegin; w < chunk.size(); ++w)
                if (!baseIds.count(chunk[w]))
                    trimmed.push_back(chunk[w]);
            chunk    = std::move(trimmed);
            chunk[0] = (static_cast<uint32_t>(chunk.size()) << 16) | kOpEntryPoint;
        }
        out.insert(out.end(), chunk.begin(), chunk.end());
    }
    if (!inserted)
        for (const auto& constant : added)
            out.insert(out.end(), constant.begin(), constant.end());

    words = std::move(out);
    return true;
}

/// Whether a member's scalar can be carried by a GL uniform at all. A 64-bit or floating-point-64
/// member has no setter to call, so it joins the array/struct members in the refusal list rather
/// than being narrowed to 32 bits behind the caller's back.
bool scalarIsUniformCarriable(const spirv_cross::SPIRType& type)
{
    switch (type.basetype) {
    case spirv_cross::SPIRType::Float:
    case spirv_cross::SPIRType::Int:
    case spirv_cross::SPIRType::UInt:
    case spirv_cross::SPIRType::Boolean: return true;
    default: return false;
    }
}

/// Slang represents a matrix in a std430 block as `struct { vec4 data[N]; }` rather than an
/// OpTypeMatrix. The generated GLSL keeps that struct, so the uniform that actually exists is
/// `block.member.data[0]` -- an array of N vec4 columns. Only vec4 columns are accepted: vec2/vec3
/// std430 arrays have a 16-byte stride but GL's vector arrays are tightly packed, so mapping those
/// would read the wrong bytes.
struct MatrixStorageArray
{
    uint32_t    columns = 0;
    std::string member;
};

std::optional<MatrixStorageArray> matrixStorageArray(const spirv_cross::CompilerGLSL& compiler,
                                                     const spirv_cross::SPIRType&    type)
{
    if (type.basetype != spirv_cross::SPIRType::Struct || type.member_types.size() != 1)
        return std::nullopt;
    const spirv_cross::SPIRType& array = compiler.get_type(type.member_types.front());
    if (array.array.size() != 1 || array.array.front() < 2 || array.array.front() > 4)
        return std::nullopt;
    const spirv_cross::SPIRType& element = compiler.get_type(array.parent_type);
    if (element.basetype != spirv_cross::SPIRType::Float || element.vecsize != 4 ||
        element.columns != 1 || !element.array.empty())
        return std::nullopt;
    return MatrixStorageArray{
        .columns = static_cast<uint32_t>(array.array.front()),
        .member  = compiler.get_member_name(type.self, 0),
    };
}

EScalarKind scalarKind(spirv_cross::SPIRType::BaseType base)
{
    switch (base) {
    case spirv_cross::SPIRType::Int: return EScalarKind::Int;
    case spirv_cross::SPIRType::UInt: return EScalarKind::Uint;
    case spirv_cross::SPIRType::Boolean: return EScalarKind::Bool;
    default: return EScalarKind::Float;
    }
}

std::string scalarName(spirv_cross::SPIRType::BaseType base)
{
    switch (base) {
    case spirv_cross::SPIRType::Int:     return "int";
    case spirv_cross::SPIRType::UInt:    return "uint";
    case spirv_cross::SPIRType::Boolean: return "uint";
    default:                             return "float";
    }
}

std::string textureGlslType(spirv_cross::CompilerGLSL& compiler, spirv_cross::TypeID id)
{
    const spirv_cross::SPIRType& type = compiler.get_type(id);
    std::string                  name = "sampler";
    if (type.basetype == spirv_cross::SPIRType::SampledImage) {
        switch (type.image.dim) {
        case spv::Dim::Dim1D:   name += "1D"; break;
        case spv::Dim::Dim3D:   name += "3D"; break;
        case spv::Dim::DimCube: name += "Cube"; break;
        default:                name += "2D"; break;
        }
        if (type.image.arrayed)
            name += "Array";
        if (type.image.depth)
            name += "Shadow";
    }
    else {
        name += type.image.dim == spv::Dim::DimCube ? "Cube" : "2D";
    }
    return name;
}

void buildCombinedSamplers(spirv_cross::CompilerGLSL& compiler)
{
    // An image the module only Loads (a palette, a lookup table) names no sampler, and the texelFetch
    // it becomes still has to name one. SPIRV-Cross folds a dummy sampler into the combined name for
    // exactly that case; with every image carrying a real sampler this creates nothing.
    const spirv_cross::VariableID dummy = compiler.build_dummy_sampler_for_combined_images();
    compiler.build_combined_image_samplers();
    spirv_cross_util::inherit_combined_sampler_bindings(compiler);
    for (const auto& combined : compiler.get_combined_image_samplers()) {
        std::string samplerName = compiler.get_name(combined.sampler_id);
        if (samplerName.empty() && dummy != spirv_cross::VariableID{}) {
            samplerName = compiler.get_name(dummy);
        }
        compiler.set_name(combined.combined_id,
                          std::string(kCombinedPrefix) + compiler.get_name(combined.image_id) + samplerName);
    }
}

void renameVaryings(spirv_cross::CompilerGLSL& compiler, EShaderStage::T stage)
{
    const spirv_cross::ShaderResources resources = compiler.get_shader_resources();
    const auto&                        variables = stage == EShaderStage::Fragment ? resources.stage_inputs : resources.stage_outputs;
    for (const auto& variable : variables) {
        if (!compiler.has_decoration(variable.id, spv::DecorationLocation))
            continue;
        const uint32_t location = compiler.get_decoration(variable.id, spv::DecorationLocation);
        spirv_cross_util::rename_interface_variable(compiler, variables, location, "ya_varying_l" + std::to_string(location));
    }
}

Reflection reflectStage(spirv_cross::CompilerGLSL& compiler, EShaderStage::T stage)
{
    Reflection                         reflection;
    const spirv_cross::ShaderResources resources = compiler.get_shader_resources();

    for (const auto& block : resources.uniform_buffers) {
        const spirv_cross::SPIRType& type = compiler.get_type(block.base_type_id);
        reflection.buffers.push_back(BufferBinding{
            compiler.get_name(block.base_type_id),
            compiler.get_decoration(block.id, spv::DecorationDescriptorSet),
            compiler.get_decoration(block.id, spv::DecorationBinding),
            type.array.empty() ? 1u : type.array[0],
        });
    }

    for (const auto& image : resources.sampled_images)
        reflection.textures.push_back(TextureBinding{
            compiler.get_name(image.id),
            compiler.get_decoration(image.id, spv::DecorationDescriptorSet),
            compiler.get_decoration(image.id, spv::DecorationBinding),
            1,
            textureGlslType(compiler, image.type_id),
            false,
        });

    for (const auto& combined : compiler.get_combined_image_samplers()) {
        const spirv_cross::SPIRType& type = compiler.get_type_from_variable(combined.combined_id);
        reflection.textures.push_back(TextureBinding{
            compiler.get_name(combined.combined_id),
            compiler.get_decoration(combined.combined_id, spv::DecorationDescriptorSet),
            compiler.get_decoration(combined.combined_id, spv::DecorationBinding),
            1,
            textureGlslType(compiler, type.self),
            true,
        });
    }

    for (const auto& block : resources.push_constant_buffers) {
        const spirv_cross::SPIRType& type = compiler.get_type(block.base_type_id);
        for (size_t index = 0; index < type.member_types.size(); ++index) {
            const spirv_cross::SPIRType& member = compiler.get_type(type.member_types[index]);
            if (const auto matrix = matrixStorageArray(compiler, member)) {
                const uint32_t memberIndex = static_cast<uint32_t>(index);
                reflection.push.push_back(PushUniform{
                    compiler.get_member_name(block.base_type_id, memberIndex),
                    std::format("{}.{}.{}[0]", compiler.get_name(block.id),
                                compiler.get_member_name(block.base_type_id, memberIndex), matrix->member),
                    stage,
                    compiler.get_member_decoration(block.base_type_id, memberIndex, spv::DecorationOffset),
                    EScalarKind::Float,
                    4,
                    1,
                    matrix->columns * 16u,
                    0,
                    false,
                    matrix->columns,
                });
                continue;
            }
            if (!member.array.empty() || member.basetype == spirv_cross::SPIRType::Struct || !scalarIsUniformCarriable(member))
                continue; // reported as unsupported by the caller
            const uint32_t    memberIndex   = static_cast<uint32_t>(index);
            const uint32_t    columns       = std::max(member.columns, 1u);
            const bool        rowMajor      = compiler.has_member_decoration(block.base_type_id, memberIndex, spv::DecorationRowMajor);
            reflection.push.push_back(PushUniform{
                compiler.get_member_name(block.base_type_id, memberIndex),
                std::format("{}.{}", compiler.get_name(block.id), compiler.get_member_name(block.base_type_id, memberIndex)),
                stage,
                compiler.get_member_decoration(block.base_type_id, memberIndex, spv::DecorationOffset),
                scalarKind(member.basetype),
                member.vecsize,
                columns,
                member.vecsize * columns * 4u,
                member.columns > 1
                    ? compiler.get_member_decoration(block.base_type_id, memberIndex, spv::DecorationMatrixStride)
                    : 0,
                rowMajor,
            });
        }
    }
    return reflection;
}

/// The push-constant members GL cannot express as a plain uniform, by name.
std::vector<std::string> unsupportedPushMembers(spirv_cross::CompilerGLSL&          compiler,
                                                const spirv_cross::ShaderResources& resources)
{
    std::vector<std::string> unsupported;
    for (const auto& block : resources.push_constant_buffers) {
        const spirv_cross::SPIRType& type = compiler.get_type(block.base_type_id);
        for (size_t index = 0; index < type.member_types.size(); ++index) {
            const spirv_cross::SPIRType& member = compiler.get_type(type.member_types[index]);
            if (matrixStorageArray(compiler, member))
                continue;
            if (!member.array.empty() || member.basetype == spirv_cross::SPIRType::Struct || !scalarIsUniformCarriable(member))
                unsupported.push_back(compiler.get_member_name(block.base_type_id, static_cast<uint32_t>(index)));
        }
    }
    return unsupported;
}

std::string applyViewportSign(std::string source, EShaderStage::T stage)
{
    if (stage != EShaderStage::Vertex)
        return source;
    const size_t mainAt = source.rfind("void main(");
    if (mainAt == std::string::npos || source.find("gl_Position") == std::string::npos)
        return source;

    const std::string prologue = std::string("uniform float ") + kViewportUniform + "; // -1.0 when the RHI viewport height was negative\n"
                                                                                    "vec4 _ya_clip_position = vec4(0.0, 0.0, 0.0, 1.0);\n"
                                                                                    "#define gl_Position _ya_clip_position\n";
    std::string       body     = source.substr(0, mainAt) + prologue + source.substr(mainAt);

    const size_t closing = body.rfind('}');
    if (closing == std::string::npos)
        return source;
    const std::string tail = std::string("#undef gl_Position\n") + "    gl_Position = vec4(_ya_clip_position.x, _ya_clip_position.y * " + kViewportUniform + ", _ya_clip_position.z, _ya_clip_position.w);\n";
    return body.substr(0, closing) + tail + body.substr(closing);
}

std::vector<uint32_t> desktopCandidates(uint32_t minVersion, uint32_t maxVersion)
{
    std::vector<uint32_t> candidates;
    for (uint32_t version : kDesktopLadder)
        if (version >= minVersion && version <= maxVersion)
            candidates.push_back(version);
    if (candidates.empty()) {
        for (uint32_t version : kDesktopLadder)
            if (version >= maxVersion) {
                candidates.push_back(version);
                break;
            }
    }
    return candidates;
}

} // namespace

std::string combinedSamplerName(const std::string& image, const std::string& sampler)
{
    return std::string(kCombinedPrefix) + image + sampler;
}

Result generate(const Request& request)
{
    Result result;
    if (request.stages.empty()) {
        result.failures.push_back({EFailureCode::EmptyModule, EShaderStage::Vertex, "request carries no stages"});
        return result;
    }

    for (const StageInput& input : request.stages) {
        if (input.stage != EShaderStage::Vertex && input.stage != EShaderStage::Fragment) {
            result.failures.push_back({EFailureCode::UnsupportedStage, input.stage, "stage is outside the compatible pipeline (vertex and fragment only)"});
            return result;
        }
        if (input.spirv.size() < 5) {
            result.failures.push_back({EFailureCode::EmptyModule, input.stage, "SPIR-V module is empty"});
            return result;
        }
        if (input.spirv[0] != kSpirvMagic) {
            result.failures.push_back({EFailureCode::BadMagic, input.stage, "not a SPIR-V module (bad magic)"});
            return result;
        }
    }

    // The draw-parameter rewrite is dialect-independent: do it once per stage on
    // a private copy, before any dialect is tried.
    std::vector<std::vector<uint32_t>> modules;
    modules.reserve(request.stages.size());
    for (const StageInput& input : request.stages) {
        std::vector<uint32_t> words = input.spirv;
        zeroDrawParameters(words);
        modules.push_back(std::move(words));
    }

    // Refusals are decided from the module itself, before any version is tried.
    for (size_t s = 0; s < request.stages.size(); ++s) {
        const EShaderStage::T              stage = request.stages[s].stage;
        spirv_cross::CompilerGLSL          compiler(modules[s]);
        const spirv_cross::ShaderResources resources = compiler.get_shader_resources();
        if (!resources.storage_buffers.empty()) {
            result.failures.push_back({EFailureCode::UnsupportedStorageBuffer, stage, "storage buffer '" + compiler.get_name(resources.storage_buffers.front().id) + "': the GL compatible pipeline has no SSBO"});
            return result;
        }
        if (!resources.storage_images.empty()) {
            result.failures.push_back({EFailureCode::UnsupportedStorageImage, stage, "storage image '" + compiler.get_name(resources.storage_images.front().id) + "': the GL compatible pipeline has no storage image"});
            return result;
        }
        const std::vector<std::string> unsupported = unsupportedPushMembers(compiler, resources);
        if (!unsupported.empty()) {
            std::string names;
            for (const std::string& name : unsupported)
                names += (names.empty() ? "" : ", ") + name;
            result.failures.push_back({EFailureCode::UnsupportedPushConstantMember, stage, "push-constant members GL cannot express as uniforms: " + names});
            return result;
        }
    }

    std::vector<uint32_t> candidates;
    if (request.dialect == EDialect::Es) {
        candidates.push_back(kEsVersion);
    }
    else {
        if (request.maxVersion < kDesktopLadder[0]) {
            result.failures.push_back({EFailureCode::NoAcceptableVersion, request.stages.front().stage, "device accepts GLSL " + std::to_string(request.maxVersion) + ", below the 330 a compatible pipeline requires"});
            return result;
        }
        candidates = desktopCandidates(request.minVersion, request.maxVersion);
    }

    std::string lastProblem;
    for (uint32_t version : candidates) {
        std::vector<StageResult> emitted;
        emitted.reserve(request.stages.size());
        bool usable = true;
        for (size_t s = 0; s < request.stages.size(); ++s) {
            const EShaderStage::T stage = request.stages[s].stage;
            try {
                spirv_cross::CompilerGLSL          compiler(modules[s]);
                spirv_cross::CompilerGLSL::Options options   = compiler.get_common_options();
                options.version                              = version;
                options.es                                   = request.dialect == EDialect::Es;
                options.separate_shader_objects              = !options.es;
                options.enable_420pack_extension             = false; // no layout(binding): GL assigns the point by name
                options.vertex.fixup_clipspace               = true;
                // Orientation is per pass: setGeometryViewport asks for the flip, a
                // fullscreen or offscreen viewport does not. A fixed flip here also turns
                // every fullscreen compose upside down, so the sign travels from the
                // viewport the recorder set (see applyViewportSign).
                options.vertex.flip_vert_y                   = false;
                options.vertex.support_nonzero_base_instance = false;
                compiler.set_common_options(options);

                buildCombinedSamplers(compiler);
                renameVaryings(compiler, stage);

                StageResult stageResult;
                stageResult.stage   = stage;
                stageResult.version = version;
                stageResult.source  = compiler.compile();
                stageResult.source = applyViewportSign(std::move(stageResult.source), stage);
                stageResult.reflection = reflectStage(compiler, stage);

                if (request.validator) {
                    const std::string problem = request.validator(stage, version, stageResult.source);
                    if (!problem.empty()) {
                        lastProblem = problem;
                        usable      = false;
                        break;
                    }
                }
                emitted.push_back(std::move(stageResult));
            }
            catch (const std::exception& error) {
                if (request.dialect == EDialect::Es) {
                    result.failures.push_back({EFailureCode::BackendError, stage, "spirv-cross cannot emit ESSL 300: " + std::string(error.what())});
                    return result;
                }
                lastProblem = error.what();
                usable      = false;
                break;
            }
        }
        if (!usable)
            continue;
        result.stages = std::move(emitted);
        return result;
    }

    result.failures.push_back({EFailureCode::NoAcceptableVersion, request.stages.front().stage, "no GLSL version in [" + std::to_string(request.minVersion) + ", " + std::to_string(request.maxVersion) + "] emits source that compiles" + (lastProblem.empty() ? std::string() : (": " + lastProblem))});
    return result;
}

} // namespace ya::gl::glslgen

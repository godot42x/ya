// Device-free acceptance for the GLSL generator.
//
// The fixtures are real SPIR-V produced by slangc from the engine's own Slang
// sources (RhiTriangle, BloomExtract), so these cases exercise the transforms on
// the same modules the runtime will hand the generator. They are generated into
// Generated/ before this target compiles; the target itself still needs no
// Slang compiler at run time and no device.
//
// The gate is NOT byte equality with the historical Python baker: that baker ran
// a different SPIRV-Cross build and pinning text to it would make the module a
// transcription rather than an implementation. What IS asserted:
//   1. two runs of the same request emit identical text (determinism);
//   2. the emitted text carries the transforms (no layout(binding), combined
//      sampler named SPIRV_Cross_Combined..., varyings renamed by location,
//      no gl_BaseVertexARB reference, the requested #version);
//   3. refusals are named, not silent.

#include "RHI/ShaderGLSL/Generator.h"

#include "BloomExtractSpv.h"
#include "PushConstantSpv.h"
#include "PushMixedSpv.h"
#include "RefusalSpv.h"
#include "RhiTriangleSpv.h"
#include "TexturedTriangleSpv.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

using namespace ya;
using namespace ya::gl::glslgen;

namespace
{

std::vector<uint32_t> triangleVert()
{
    return std::vector<uint32_t>(ya_shadergen_fixtures::kRhiTriangleVertSpv,
                                 ya_shadergen_fixtures::kRhiTriangleVertSpv + ya_shadergen_fixtures::kRhiTriangleVertSpv_size);
}

std::vector<uint32_t> triangleFrag()
{
    return std::vector<uint32_t>(ya_shadergen_fixtures::kRhiTriangleFragSpv,
                                 ya_shadergen_fixtures::kRhiTriangleFragSpv + ya_shadergen_fixtures::kRhiTriangleFragSpv_size);
}

std::vector<uint32_t> ssboFrag()
{
    return std::vector<uint32_t>(ya_shadergen_fixtures::kSsboFragSpv,
                                 ya_shadergen_fixtures::kSsboFragSpv + ya_shadergen_fixtures::kSsboFragSpv_size);
}

std::vector<uint32_t> pushArrayFrag()
{
    return std::vector<uint32_t>(ya_shadergen_fixtures::kPushArrayFragSpv,
                                 ya_shadergen_fixtures::kPushArrayFragSpv + ya_shadergen_fixtures::kPushArrayFragSpv_size);
}

std::vector<uint32_t> texturedVert()
{
    return std::vector<uint32_t>(ya_shadergen_fixtures::kRhiTexturedTriangleVertSpv,
                                 ya_shadergen_fixtures::kRhiTexturedTriangleVertSpv + ya_shadergen_fixtures::kRhiTexturedTriangleVertSpv_size);
}

std::vector<uint32_t> texturedFrag()
{
    return std::vector<uint32_t>(ya_shadergen_fixtures::kRhiTexturedTriangleFragSpv,
                                 ya_shadergen_fixtures::kRhiTexturedTriangleFragSpv + ya_shadergen_fixtures::kRhiTexturedTriangleFragSpv_size);
}

std::vector<uint32_t> bloomExtractFrag()
{
    return std::vector<uint32_t>(ya_shadergen_fixtures::kBloomExtractFragSpv,
                                 ya_shadergen_fixtures::kBloomExtractFragSpv + ya_shadergen_fixtures::kBloomExtractFragSpv_size);
}

std::vector<uint32_t> pushMixedFrag()
{
    return std::vector<uint32_t>(ya_shadergen_fixtures::kPushMixedFragSpv,
                                 ya_shadergen_fixtures::kPushMixedFragSpv + ya_shadergen_fixtures::kPushMixedFragSpv_size);
}

std::vector<uint32_t> pushConstantFrag()
{
    return std::vector<uint32_t>(ya_shadergen_fixtures::kPushConstantFragSpv,
                                 ya_shadergen_fixtures::kPushConstantFragSpv + ya_shadergen_fixtures::kPushConstantFragSpv_size);
}

bool contains(const std::string& haystack, const std::string& needle)
{
    return haystack.find(needle) != std::string::npos;
}

Request triangleRequest(EDialect dialect = EDialect::Desktop)
{
    Request request;
    request.dialect = dialect;
    request.stages.push_back({EShaderStage::Vertex, triangleVert()});
    request.stages.push_back({EShaderStage::Fragment, triangleFrag()});
    return request;
}

const StageResult* findStage(const Result& result, EShaderStage::T stage)
{
    for (const StageResult& stageResult : result.stages)
        if (stageResult.stage == stage)
            return &stageResult;
    return nullptr;
}

} // namespace

TEST(ShaderGlslGen, DesktopTriangleEmitsBothStages)
{
    const Result result = generate(triangleRequest());
    ASSERT_TRUE(result.ok()) << (result.failures.empty() ? "" : result.failures.front().detail);
    ASSERT_EQ(result.stages.size(), 2u);

    const StageResult* vertex   = findStage(result, EShaderStage::Vertex);
    const StageResult* fragment = findStage(result, EShaderStage::Fragment);
    ASSERT_NE(vertex, nullptr);
    ASSERT_NE(fragment, nullptr);

    EXPECT_EQ(vertex->version, 330u);
    EXPECT_EQ(fragment->version, 330u);
    EXPECT_TRUE(contains(vertex->source, "#version 330"));
    EXPECT_TRUE(contains(fragment->source, "#version 330"));
    EXPECT_TRUE(contains(vertex->source, "gl_Position"));
}

TEST(ShaderGlslGen, TwoRunsAreByteIdentical)
{
    const Result first  = generate(triangleRequest());
    const Result second = generate(triangleRequest());
    ASSERT_TRUE(first.ok());
    ASSERT_TRUE(second.ok());
    ASSERT_EQ(first.stages.size(), second.stages.size());
    for (size_t index = 0; index < first.stages.size(); ++index) {
        EXPECT_EQ(first.stages[index].source, second.stages[index].source);
        EXPECT_EQ(first.stages[index].version, second.stages[index].version);
    }
}

TEST(ShaderGlslGen, DrawParametersAreZeroedOnDesktop)
{
    // Slang emits a BaseVertex read for SV_VertexID. macOS GL 4.1 has no
    // GL_ARB_shader_draw_parameters, so an emitted gl_BaseVertexARB reference
    // does not compile at all; the transform has to happen for desktop too.
    const Result result = generate(triangleRequest());
    ASSERT_TRUE(result.ok());
    for (const StageResult& stage : result.stages) {
        EXPECT_FALSE(contains(stage.source, "gl_BaseVertexARB")) << stage.source;
        EXPECT_FALSE(contains(stage.source, "gl_BaseInstanceARB")) << stage.source;
    }
}

TEST(ShaderGlslGen, NoBindingQualifierIsEmitted)
{
    // A binding qualifier needs GL 4.2 (GL_ARB_shading_language_420pack); a 3.30
    // core context rejects the whole module. The binding point is a runtime
    // decision (glUniformBlockBinding / glUniform1i), so the source must not state it.
    const Result result = generate(triangleRequest());
    ASSERT_TRUE(result.ok());
    for (const StageResult& stage : result.stages)
        EXPECT_FALSE(contains(stage.source, "binding =")) << stage.source;
}

TEST(ShaderGlslGen, CombinedSamplerIsNamedAndReflected)
{
    Request request;
    request.dialect = EDialect::Desktop;
    request.stages.push_back({EShaderStage::Fragment, bloomExtractFrag()});

    const Result result = generate(request);
    ASSERT_TRUE(result.ok()) << (result.failures.empty() ? "" : result.failures.front().detail);
    const StageResult& fragment = result.stages.front();

    // A separate Texture2D + SamplerState pair becomes one combined sampler, and
    // the name has to be the stable spelling the backend binds by.
    const std::string expected = combinedSamplerName("inputTexture", "inputSampler");
    EXPECT_TRUE(contains(fragment.source, expected)) << fragment.source;

    bool found = false;
    for (const TextureBinding& texture : fragment.reflection.textures)
        if (texture.name == expected) {
            found = true;
            EXPECT_TRUE(texture.combined);
            EXPECT_EQ(texture.glslType, "sampler2D");
        }
    EXPECT_TRUE(found) << "reflection did not report the combined sampler";
}

TEST(ShaderGlslGen, VaryingsAreRenamedByLocation)
{
    // Two separately compiled stages agree on a LOCATION, not on a name: spirv-cross
    // names the vertex output after the entry point and the fragment input after the
    // struct member. The generator makes both sides ya_varying_l<location>, so the
    // names on either side of the link match by construction. RhiTriangle has no
    // varying, so this uses the textured triangle, whose uv crosses the boundary.
    Request request;
    request.stages.push_back({EShaderStage::Vertex, texturedVert()});
    request.stages.push_back({EShaderStage::Fragment, texturedFrag()});

    const Result result = generate(request);
    ASSERT_TRUE(result.ok()) << (result.failures.empty() ? "" : result.failures.front().detail);
    const StageResult* vertex   = findStage(result, EShaderStage::Vertex);
    const StageResult* fragment = findStage(result, EShaderStage::Fragment);
    ASSERT_NE(vertex, nullptr);
    ASSERT_NE(fragment, nullptr);
    EXPECT_TRUE(contains(vertex->source, "out vec2 ya_varying_l0")) << vertex->source;
    EXPECT_TRUE(contains(fragment->source, "in vec2 ya_varying_l0")) << fragment->source;
}

TEST(ShaderGlslGen, PushConstantBecomesAnOrdinaryUniform)
{
    // GL has no push constants. A block whose members can all be plain uniforms is emitted as a
    // plain uniform struct -- which is why the reflection has to report each member's place and
    // type: the sink writes them one by one. A member that cannot take that shape is refused by
    // name instead (PushConstantArrayMemberIsRefusedByName).
    //
    // This is also why the case is not held to byte equality with the SDK's spirv-cross CLI: the
    // emitted text IS that CLI's text for the same module (spirv-cross --version 330
    // --separate-shader-objects --no-420pack-extension is identical here), while the other cases
    // differ from it only by this backend's transforms (separate-shader-objects prologue and
    // location-renamed varyings), so structure is what the gate has to read.
    Request request;
    request.stages.push_back({EShaderStage::Fragment, pushConstantFrag()});

    const Result result = generate(request);
    ASSERT_TRUE(result.ok()) << (result.failures.empty() ? "" : result.failures.front().detail);
    const StageResult* fragment = findStage(result, EShaderStage::Fragment);
    ASSERT_NE(fragment, nullptr);

    // A plain uniform struct, not a uniform block: a block needs a binding point (GL 4.2) and a
    // fill path that knows the block's layout, while pc.<member> keeps the shader's own access
    // path and lets each member be written by name.
    EXPECT_TRUE(contains(fragment->source, "uniform ")) << fragment->source;
    EXPECT_TRUE(contains(fragment->source, " pc;")) << fragment->source << "the struct has to stay addressable as pc";
    EXPECT_TRUE(contains(fragment->source, "pc.tint")) << fragment->source << "the member access path has to survive";
    EXPECT_FALSE(contains(fragment->source, "push_constant")) << fragment->source;
    EXPECT_FALSE(contains(fragment->source, "layout(std140)")) << fragment->source;

    ASSERT_EQ(fragment->reflection.push.size(), 2u);
    const PushUniform& tint = fragment->reflection.push[0];
    EXPECT_EQ(tint.name, "tint");
    EXPECT_EQ(tint.uniform, "pc.tint") << "the sink queries glGetUniformLocation with this";
    EXPECT_EQ(tint.stage, EShaderStage::Fragment);
    EXPECT_EQ(tint.offset, 0u);
    EXPECT_EQ(tint.kind, EScalarKind::Float);
    EXPECT_EQ(tint.components, 4u);
    EXPECT_EQ(tint.columns, 1u);
    EXPECT_EQ(tint.bytes, 16u);
    const PushUniform& scale = fragment->reflection.push[1];
    EXPECT_EQ(scale.name, "scale");
    EXPECT_EQ(scale.stage, EShaderStage::Fragment);
    EXPECT_EQ(scale.offset, 16u);
    EXPECT_EQ(scale.kind, EScalarKind::Float);
    EXPECT_EQ(scale.components, 1u);
    EXPECT_EQ(scale.bytes, 4u);
}

TEST(ShaderGlslGen, PushConstantMembersCarryTheirUniformType)
{
    // The sink picks its GL call from this table, so the table has to say more than "a float at
    // byte 16": an int vector is uploaded with glUniform2iv, a matrix with glUniformMatrix3fv.
    // The byte offsets are the push-constant layout's, which is why they need not match where the
    // emitted struct puts the member.
    Request request;
    request.stages.push_back({EShaderStage::Fragment, pushMixedFrag()});

    const Result result = generate(request);
    ASSERT_TRUE(result.ok()) << (result.failures.empty() ? "" : result.failures.front().detail);
    const StageResult* fragment = findStage(result, EShaderStage::Fragment);
    ASSERT_NE(fragment, nullptr);
    ASSERT_EQ(fragment->reflection.push.size(), 4u);

    const auto byName = [&](const std::string& name) -> const PushUniform& {
        for (const PushUniform& member : fragment->reflection.push)
            if (member.name == name)
                return member;
        return fragment->reflection.push.front();
    };

    const PushUniform& tint = byName("tint");
    EXPECT_EQ(tint.kind, EScalarKind::Float);
    EXPECT_EQ(tint.components, 4u);
    EXPECT_EQ(tint.columns, 1u);
    EXPECT_EQ(tint.bytes, 16u);

    const PushUniform& mode = byName("mode");
    EXPECT_EQ(mode.kind, EScalarKind::Int);
    EXPECT_EQ(mode.components, 2u);
    EXPECT_EQ(mode.bytes, 8u);

    const PushUniform& scale = byName("scale");
    EXPECT_EQ(scale.kind, EScalarKind::Float);
    EXPECT_EQ(scale.components, 3u);
    EXPECT_EQ(scale.bytes, 12u);

    const PushUniform& basis = byName("basis");
    EXPECT_EQ(basis.uniform, "pc.basis") << "the block instance is the shader's own name, not a fixed 'pc'";
    EXPECT_EQ(basis.kind, EScalarKind::Float);
    EXPECT_EQ(basis.components, 3u) << "a mat3 has three rows";
    EXPECT_EQ(basis.columns, 3u);
    EXPECT_EQ(basis.bytes, 36u);
    EXPECT_EQ(basis.matrixStride, 16u) << "std430 pads each row of a row-major mat3 to 16 bytes";
    // The SPIR-V block declares RowMajor; that describes the shader's declared layout, not the
    // recorder's bytes. Push constants are raw bytes from the column-major CPU mirror, so the
    // GL sink uploads them with transpose = GL_FALSE.
    EXPECT_TRUE(basis.rowMajor);
}

TEST(ShaderGlslGen, EsDialectDeclares300Es)
{
    const Result result = generate(triangleRequest(EDialect::Es));
    ASSERT_TRUE(result.ok()) << (result.failures.empty() ? "" : result.failures.front().detail);
    for (const StageResult& stage : result.stages) {
        EXPECT_EQ(stage.version, 300u);
        EXPECT_TRUE(contains(stage.source, "#version 300 es")) << stage.source;
    }
}

TEST(ShaderGlslGen, VersionLadderStepsUpToTheDeviceCeiling)
{
    Request request     = triangleRequest();
    request.minVersion  = 410;
    request.maxVersion  = 410;
    const Result result = generate(request);
    ASSERT_TRUE(result.ok());
    for (const StageResult& stage : result.stages) {
        EXPECT_EQ(stage.version, 410u);
        EXPECT_TRUE(contains(stage.source, "#version 410")) << stage.source;
    }
}

TEST(ShaderGlslGen, VersionBelowTheFloorIsRefusedByName)
{
    Request request     = triangleRequest();
    request.minVersion  = 300;
    request.maxVersion  = 300;
    const Result result = generate(request);
    EXPECT_FALSE(result.ok());
    ASSERT_FALSE(result.failures.empty());
    EXPECT_EQ(result.failures.front().code, EFailureCode::NoAcceptableVersion);
    EXPECT_TRUE(contains(result.failures.front().detail, "330"));
}

TEST(ShaderGlslGen, StorageBufferIsRefusedByName)
{
    // A storage buffer has no compatible-pipeline equivalent. It must be named,
    // never silently turned into something that renders.
    Request request;
    request.stages.push_back({EShaderStage::Fragment, ssboFrag()});
    const Result result = generate(request);
    EXPECT_FALSE(result.ok());
    ASSERT_FALSE(result.failures.empty());
    EXPECT_EQ(result.failures.front().code, EFailureCode::UnsupportedStorageBuffer);
    EXPECT_TRUE(contains(result.failures.front().detail, "outBuffer")) << result.failures.front().detail;
}

TEST(ShaderGlslGen, PushConstantArrayMemberIsRefusedByName)
{
    // GL has no push constants; a scalar/vector/matrix member flattens to a plain
    // uniform, but an array member has no single uniform to point at, so it is
    // named rather than dropped.
    Request request;
    request.stages.push_back({EShaderStage::Fragment, pushArrayFrag()});
    const Result result = generate(request);
    EXPECT_FALSE(result.ok());
    ASSERT_FALSE(result.failures.empty());
    EXPECT_EQ(result.failures.front().code, EFailureCode::UnsupportedPushConstantMember);
    EXPECT_TRUE(contains(result.failures.front().detail, "weights")) << result.failures.front().detail;
}

TEST(ShaderGlslGen, ComputeStageIsRefusedByName)
{
    Request request;
    request.stages.push_back({EShaderStage::Compute, triangleVert()});
    const Result result = generate(request);
    EXPECT_FALSE(result.ok());
    ASSERT_FALSE(result.failures.empty());
    EXPECT_EQ(result.failures.front().code, EFailureCode::UnsupportedStage);
}

TEST(ShaderGlslGen, EmptyModuleIsRefusedByName)
{
    Request request;
    request.stages.push_back({EShaderStage::Vertex, {}});
    const Result result = generate(request);
    EXPECT_FALSE(result.ok());
    ASSERT_FALSE(result.failures.empty());
    EXPECT_EQ(result.failures.front().code, EFailureCode::EmptyModule);
}

TEST(ShaderGlslGen, NonSpirvInputIsRefusedByName)
{
    Request request;
    request.stages.push_back({EShaderStage::Fragment, {0xDEADBEEFu, 1u, 2u, 3u, 4u}});
    const Result result = generate(request);
    EXPECT_FALSE(result.ok());
    ASSERT_FALSE(result.failures.empty());
    EXPECT_EQ(result.failures.front().code, EFailureCode::BadMagic);
}

TEST(ShaderGlslGen, ValidatorRejectionStepsTheLadderAndReportsWhenExhausted)
{
    // The offline bake passes glslang here: a rung the validator rejects must move
    // to the next one, and when every rung is rejected the reason has to survive.
    Request request    = triangleRequest();
    request.minVersion = 330;
    request.maxVersion = 410;
    request.validator  = [](EShaderStage::T, uint32_t version, const std::string&) -> std::string
    {
        return version < 410 ? "rejected for the test" : std::string();
    };
    const Result stepped = generate(request);
    ASSERT_TRUE(stepped.ok());
    for (const StageResult& stage : stepped.stages)
        EXPECT_EQ(stage.version, 410u);

    Request alwaysRejected    = triangleRequest();
    alwaysRejected.minVersion = 330;
    alwaysRejected.maxVersion = 410;
    alwaysRejected.validator  = [](EShaderStage::T, uint32_t, const std::string&) -> std::string
    {
        return "rejected for the test";
    };
    const Result refused = generate(alwaysRejected);
    EXPECT_FALSE(refused.ok());
    ASSERT_FALSE(refused.failures.empty());
    EXPECT_EQ(refused.failures.front().code, EFailureCode::NoAcceptableVersion);
    EXPECT_TRUE(contains(refused.failures.front().detail, "rejected for the test"));
}

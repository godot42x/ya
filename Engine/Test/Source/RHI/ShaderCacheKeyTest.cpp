#include "RHI/Shader/ShaderInternal.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace ya
{

namespace
{

/// The hash is the identity of a materialised module, so it has to answer two things at once: the
/// same input under the same compiler is the same key (or every run recompiles), and a different
/// compiler is a different key (or an upgrade keeps serving payloads the new compiler never made).
std::vector<shader_internal::ShaderStageSource> OneStage()
{
    // An empty path keeps the hash off the filesystem: this test asks about the key's ingredients,
    // not about dependency scanning.
    return {shader_internal::ShaderStageSource{.stage = EShaderStage::Vertex, .path = "", .source = "float f() { return 0; }"}};
}

const std::vector<std::string> kDefines{"YA_GL 2"};

} // namespace

TEST(ShaderCacheKey, SameSourcesAndCompilerGiveTheSameKey)
{
    EXPECT_EQ(shader_internal::buildShaderSourceHash(OneStage(), kDefines, "slang 1.2.3"),
              shader_internal::buildShaderSourceHash(OneStage(), kDefines, "slang 1.2.3"));
}

TEST(ShaderCacheKey, AnotherCompilerGivesAnotherKey)
{
    EXPECT_NE(shader_internal::buildShaderSourceHash(OneStage(), kDefines, "slang 1.2.3"),
              shader_internal::buildShaderSourceHash(OneStage(), kDefines, "slang 1.2.4"));
}

TEST(ShaderCacheKey, AnotherDefineGivesAnotherKey)
{
    EXPECT_NE(shader_internal::buildShaderSourceHash(OneStage(), kDefines, "slang 1.2.3"),
              shader_internal::buildShaderSourceHash(OneStage(), {"YA_GL 3"}, "slang 1.2.3"));
}

TEST(ShaderCacheKey, AnotherSourceGivesAnotherKey)
{
    auto other = OneStage();
    other.front().source = "float f() { return 1; }";
    EXPECT_NE(shader_internal::buildShaderSourceHash(OneStage(), kDefines, "slang 1.2.3"),
              shader_internal::buildShaderSourceHash(other, kDefines, "slang 1.2.3"));
}

} // namespace ya

// End-to-end packaging round trip: a recorded description manifest is compiled offline into a
// disk cache, and the cache-only reader serves the module back without a compiler or device.

#include "RHI/Shader.h"

#include "RHI/Shader/ShaderInternal.h"
#include "RHI/ShaderSlang/Precompile.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace ya
{
namespace
{

std::filesystem::path freshRoot()
{
    const auto root = std::filesystem::temp_directory_path() / "ya-shader-precompile-test";
    std::filesystem::remove_all(root);
    return root;
}

std::string manifestTextOf(const std::filesystem::path& cacheRoot)
{
    std::ifstream input(shader_internal::shaderCacheManifestPath(cacheRoot));
    std::stringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
}

TEST(ShaderPrecompileTest, AManifestCompiledOfflineIsServedByTheCacheOnlyReader)
{
    const auto root     = freshRoot();
    const auto cache    = root / "cache";
    const auto manifest = root / "descs.jsonl";
    std::filesystem::create_directories(root);

    const ShaderDesc desc{.shaderName = "Test/RhiTriangle.slang"};
    ASSERT_TRUE(appendShaderDescManifest(manifest, desc, desc.cacheKey()));

    // Absolute source root: other suites leave a process-wide VFS rooted at their own temp dir,
    // and an absolute path is the boundary spelling that VFS reads physically.
    const auto shaderRoot = std::filesystem::current_path() / "Engine/Shader/Slang";
    const auto failed     = shader_slang::precompileShadersFromManifest(
        manifest.string(), shaderRoot.string(), cache.string());
    EXPECT_TRUE(failed.empty());

    EXPECT_TRUE(std::filesystem::exists(shader_internal::resolveShaderCachePath(cache, desc.cacheKey())))
        << "the offline step writes the module under the key the product will ask for";

    CacheOnlyProcessor reader(cache);
    ASSERT_TRUE(reader.loadManifest(manifestTextOf(cache)));
    const auto served = reader.process(desc);
    ASSERT_TRUE(served.has_value());
    EXPECT_EQ(served->size(), 2u) << "vertex and fragment stages come back from the cache";
}

TEST(ShaderPrecompileTest, AManifestEntryThatCannotCompileFailsByName)
{
    const auto root     = freshRoot();
    const auto cache    = root / "cache";
    const auto manifest = root / "descs.jsonl";
    std::filesystem::create_directories(root);

    const ShaderDesc desc{.shaderName = "Test/DoesNotExist.slang"};
    ASSERT_TRUE(appendShaderDescManifest(manifest, desc, desc.cacheKey()));

    const auto shaderRoot = std::filesystem::current_path() / "Engine/Shader/Slang";
    const auto failed     = shader_slang::precompileShadersFromManifest(
        manifest.string(), shaderRoot.string(), cache.string());
    ASSERT_EQ(failed.size(), 1u);
    EXPECT_EQ(failed.front(), desc.cacheKey());
    EXPECT_FALSE(std::filesystem::exists(shader_internal::resolveShaderCachePath(cache, desc.cacheKey())))
        << "a failed compile must not leave a module the reader would trust";
}

} // namespace
} // namespace ya

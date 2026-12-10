#include "RHI/Shader.h"

#include "RHI/Shader/ShaderInternal.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace ya
{
namespace
{

constexpr uint32_t kSpirvMagic = 0x07230203;

std::filesystem::path freshCacheRoot()
{
    const auto root = std::filesystem::temp_directory_path() / "ya-cache-only-processor-test";
    std::filesystem::remove_all(root);
    return root;
}

IShaderProcessor::stage2spirv_t sampleModule()
{
    IShaderProcessor::stage2spirv_t module;
    module[EShaderStage::Vertex]   = {kSpirvMagic, 0x00010000u, 0x00000001u};
    module[EShaderStage::Fragment] = {kSpirvMagic, 0x00010000u, 0x00000002u};
    return module;
}

struct StandInProcessor final : IShaderProcessor
{
    std::optional<stage2spirv_t> process(const ShaderDesc&, EShaderProcessMode) override
    {
        return stage2spirv_t{};
    }
    ShaderReflection::ShaderResources reflect(EShaderStage::T, const std::vector<ir_t>&) override
    {
        return ShaderReflection::ShaderResources{};
    }
};

TEST(CacheOnlyProcessorTest, ServesTheShippedModuleWithoutACompiler)
{
    const auto     root        = freshCacheRoot();
    const auto     module      = sampleModule();
    const ShaderDesc desc{.shaderName = "CacheOnly/Only.slang"};
    const auto       cacheKey  = desc.cacheKey();
    constexpr uint64_t sourceHash = 0x0123456789abcdefULL;

    const auto cachePath = root / "Slang" / shader_internal::makeCacheFileName(cacheKey);
    ASSERT_TRUE(shader_internal::saveShaderDiskCache(cachePath, sourceHash, module));

    CacheOnlyProcessor processor(root);
    ASSERT_TRUE(processor.loadManifest(cacheKey + "\t0123456789abcdef\n"));

    const auto loaded = processor.process(desc);
    ASSERT_TRUE(loaded.has_value());
    EXPECT_EQ(*loaded, module);
}

TEST(CacheOnlyProcessorTest, RefusesADescriptionTheManifestDoesNotList)
{
    const auto       root   = freshCacheRoot();
    const ShaderDesc desc{.shaderName = "CacheOnly/Missing.slang"};

    CacheOnlyProcessor processor(root);
    ASSERT_TRUE(processor.loadManifest("Some/Other.slang\t0000000000000001\n"));

    EXPECT_FALSE(processor.process(desc).has_value());
}

TEST(CacheOnlyProcessorTest, RefusesARecompileBecauseItHasNoCompiler)
{
    const auto     root       = freshCacheRoot();
    const auto     module     = sampleModule();
    const ShaderDesc desc{.shaderName = "CacheOnly/Recompile.slang"};
    const auto       cacheKey = desc.cacheKey();

    ASSERT_TRUE(shader_internal::saveShaderDiskCache(
        root / "Slang" / shader_internal::makeCacheFileName(cacheKey), 7u, module));

    CacheOnlyProcessor processor(root);
    ASSERT_TRUE(processor.loadManifest(cacheKey + "\t0000000000000007\n"));
    EXPECT_TRUE(processor.process(desc).has_value());
    EXPECT_TRUE(processor.process(desc, EShaderProcessMode::CacheOnly).has_value())
        << "the explicit packaging mode is served by the cache-only reader";
    EXPECT_FALSE(processor.process(desc, EShaderProcessMode::ForceRecompile).has_value())
        << "a cache-only processor must not pretend to rebuild a module";
}

TEST(CacheOnlyProcessorTest, TheManifestACompileWritesIsTheManifestTheReaderNeeds)
{
    // The writer and the reader are two different targets now (the compiler records, the packaged
    // run reads). This is the round trip that keeps them from drifting into two formats.
    const auto              root     = freshCacheRoot();
    const auto              module   = sampleModule();
    const ShaderDesc        first{.shaderName = "CacheOnly/First.slang"};
    const ShaderDesc        second{.shaderName = "CacheOnly/Second.slang"};
    constexpr uint64_t      firstHash  = 0x00000000000000a1ULL;
    constexpr uint64_t      secondHash = 0x00000000000000b2ULL;

    ASSERT_TRUE(shader_internal::saveShaderDiskCache(
        shader_internal::resolveShaderCachePath(root, first.cacheKey()), firstHash, module));
    ASSERT_TRUE(shader_internal::recordShaderCacheEntry(root, first.cacheKey(), firstHash));
    ASSERT_TRUE(shader_internal::recordShaderCacheEntry(root, second.cacheKey(), secondHash));

    std::ifstream manifest(shader_internal::shaderCacheManifestPath(root));
    ASSERT_TRUE(manifest.is_open());
    std::stringstream buffer;
    buffer << manifest.rdbuf();

    CacheOnlyProcessor processor(root);
    ASSERT_TRUE(processor.loadManifest(buffer.str()));
    EXPECT_TRUE(processor.process(first).has_value()) << "the recorded module is readable";
    EXPECT_TRUE(processor.process(first, EShaderProcessMode::ForceRecompile).has_value() == false);
    // Recorded but never written: the manifest names it and the cache does not have it.
    EXPECT_FALSE(processor.process(second).has_value());
}

TEST(ShaderProcessorFactoryTest, TheDefaultProcessorCannotCompile)
{
    // The portable layer links no compiler, so an un-injected factory must hand back the
    // cache-only reader. A caller that needs compilation injects it and says so.
    auto processor = ShaderProcessorFactory()
                         .withShaderStoragePath("Engine/Shader/Slang")
                         .withCachedStoragePath("Intermediate/Shader")
                         .FactoryNew();

    ASSERT_NE(processor, nullptr);
    EXPECT_NE(dynamic_cast<CacheOnlyProcessor*>(processor.get()), nullptr);
}

TEST(ShaderProcessorFactoryTest, AnInjectedFactoryReplacesTheCompiler)
{
    auto injected = std::make_shared<StandInProcessor>();

    auto processor = ShaderProcessorFactory()
                         .withProcessorFactory([injected] { return injected; })
                         .FactoryNew();

    EXPECT_EQ(processor, injected);
}

} // namespace

} // namespace ya

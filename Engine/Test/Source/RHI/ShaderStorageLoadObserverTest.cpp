#include "RHI/Shader.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace ya
{

namespace
{

/// A processor that compiles nothing: the questions here are when the storage reports a loaded
/// description and when it stops, not what Slang produces.
struct CountingProcessor final : IShaderProcessor
{
    std::optional<stage2spirv_t> process(const ShaderDesc&, EShaderProcessMode) override
    {
        ++compiles;
        return stage2spirv_t{};
    }

    ShaderReflection::ShaderResources reflect(EShaderStage::T, const std::vector<ir_t>&) override
    {
        return ShaderReflection::ShaderResources{};
    }

    uint32_t compiles = 0;
};

TEST(ShaderStorageLoadObserverTest, ReportsEachLoadAndDetachesForGood)
{
    auto processor = std::make_shared<CountingProcessor>();
    auto storage   = std::make_shared<ShaderStorage>(processor);
    ASSERT_NE(storage, nullptr);

    const ShaderDesc desc{.shaderName = "Observer/Only.slang"};
    ASSERT_FALSE(desc.cacheKey().empty());

    uint32_t    calls = 0;
    std::string seen;
    storage->setLoadObserver(
        [&](const ShaderDesc& loaded)
        {
            ++calls;
            seen = loaded.cacheKey();
        });

    storage->load(desc);
    EXPECT_EQ(calls, 1u);
    EXPECT_EQ(seen, desc.cacheKey());
    EXPECT_EQ(processor->compiles, 1u);

    // A description already in the cache still reports: the caller may be the first one to build a
    // pipeline from it, and that is what registers it with a hot-reload service.
    const uint64_t generationAfterCompile = storage->generation();
    storage->load(desc);
    EXPECT_EQ(calls, 2u);
    EXPECT_EQ(processor->compiles, 1u) << "the second call was a cache hit";
    EXPECT_EQ(storage->generation(), generationAfterCompile) << "a hit stores nothing, so nothing moved";

    storage->setLoadObserver({});
    storage->load(desc);
    storage->load(ShaderDesc{.shaderName = "Observer/Other.slang"});
    EXPECT_EQ(calls, 2u) << "a detached observer is never called again";
    EXPECT_EQ(processor->compiles, 2u);
    EXPECT_GT(storage->generation(), generationAfterCompile) << "a stored module moves the generation";
}

} // namespace

} // namespace ya

// Packaging policy of ShaderStorage: the mode a load asks the processor for, and the description
// manifest the offline precompile step consumes. Both are pinned without a compiler or a device.

#include "RHI/Shader.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace ya
{
namespace
{

constexpr uint32_t kSpirvMagic = 0x07230203;

IShaderProcessor::stage2spirv_t sampleModule()
{
    IShaderProcessor::stage2spirv_t module;
    module[EShaderStage::Vertex]   = {kSpirvMagic, 0x00010000u, 0x00000001u};
    module[EShaderStage::Fragment] = {kSpirvMagic, 0x00010000u, 0x00000002u};
    return module;
}

struct ModeRecordingProcessor final : IShaderProcessor
{
    std::vector<EShaderProcessMode> modes;

    std::optional<stage2spirv_t> process(const ShaderDesc&, EShaderProcessMode mode) override
    {
        modes.push_back(mode);
        return sampleModule();
    }
    ShaderReflection::ShaderResources reflect(EShaderStage::T, const std::vector<ir_t>&) override
    {
        return ShaderReflection::ShaderResources{};
    }
};

std::filesystem::path freshRoot(std::string_view name)
{
    const auto root = std::filesystem::temp_directory_path() / std::filesystem::path(name);
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    return root;
}

TEST(ShaderStoragePackagingTest, RequirePrebuiltTurnsUseCacheIntoCacheOnly)
{
    auto processor = std::make_shared<ModeRecordingProcessor>();
    ShaderStorage storage(processor);
    storage.setRequirePrebuilt(true);

    const ShaderDesc desc{.shaderName = "Packaging/Only.slang"};
    ASSERT_NE(storage.load(desc), nullptr);
    ASSERT_EQ(processor->modes.size(), 1u);
    EXPECT_EQ(processor->modes.back(), EShaderProcessMode::CacheOnly)
        << "a shipped run must not fall back to compiling";

    ASSERT_NE(storage.load(desc), nullptr);
    EXPECT_EQ(processor->modes.size(), 1u) << "the second load is served from memory";

    ASSERT_NE(storage.load(desc, EShaderProcessMode::ForceRecompile), nullptr);
    ASSERT_EQ(processor->modes.size(), 2u);
    EXPECT_EQ(processor->modes.back(), EShaderProcessMode::ForceRecompile)
        << "hot reload names recompilation explicitly and keeps it";

    storage.validate(ShaderDesc{.shaderName = "Packaging/Probe.slang"});
    EXPECT_EQ(processor->modes.size(), 2u)
        << "the compile-check probe is not compiled in a prebuilt-only run";
}

TEST(ShaderStoragePackagingTest, LoadRecordsTheDescriptionTheOfflineStepRebuilds)
{
    const auto root     = freshRoot("ya-shader-storage-packaging-test");
    const auto manifest = root / "descs.jsonl";

    auto          processor = std::make_shared<ModeRecordingProcessor>();
    ShaderStorage storage(processor);
    storage.setManifestPath(manifest.string());

    const ShaderDesc desc{
        .sourceMode = ShaderDesc::ESourceMode::StageFiles,
        .stageFiles = {
            {.stage = EShaderStage::Vertex, .file = "Test/RhiTriangle.slang", .entryName = "vertMain"},
            {.stage = EShaderStage::Fragment, .file = "Test/RhiTriangle.slang", .entryName = "fragMain"},
        },
        .defines = {"YA_INDEXED_TEXTURE_PROFILE 2"},
    };
    ASSERT_NE(storage.load(desc), nullptr);

    std::ifstream input(manifest);
    ASSERT_TRUE(input.is_open());
    std::string line;
    ASSERT_TRUE(std::getline(input, line));
    const auto entry = nlohmann::json::parse(line);

    EXPECT_EQ(entry["cacheKey"], desc.cacheKey());
    EXPECT_EQ(entry["stageMode"], "stageFiles");
    ASSERT_EQ(entry["stages"].size(), 2u);
    EXPECT_EQ(entry["stages"][0]["file"], "Test/RhiTriangle.slang");
    EXPECT_EQ(entry["stages"][0]["entry"], "vertMain");
    EXPECT_EQ(entry["stages"][1]["file"], "Test/RhiTriangle.slang");
    EXPECT_EQ(entry["stages"][1]["entry"], "fragMain");
    ASSERT_EQ(entry["defines"].size(), 1u);
    EXPECT_EQ(entry["defines"][0], "YA_INDEXED_TEXTURE_PROFILE 2")
        << "defines are part of the module identity and must survive the round trip";
}

} // namespace
} // namespace ya

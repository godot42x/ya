#include "Render3D/Common/AntiAliasingMode.h"
#include "Render3D/Common/PostProcessingStage.h"
#include "Render3D/Common/PostProcessingStateConfig.h"
#include "Render3D/Common/RenderPipelineSettings.h"
#include "Render3D/Common/ViewGraphName.h"
#include "Render3D/Pipelines/BasicPostprocessing.h"

#include "Core/Config/ConfigManager.h"
#include "Core/System/VirtualFileSystem.h"
#include "Graph/RenderGraph.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>

namespace ya
{
namespace
{

RGTextureHandle createTestTexture(RenderGraph& graph, const char* label)
{
    return graph.createTexture(RGTextureDesc{
        .label  = label,
        .format = EFormat::R8G8B8A8_UNORM,
        .extent = Extent3D{64, 64, 1},
        .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });
}

class PostProcessingFxaaConfigTest : public ::testing::Test
{
  protected:
    std::filesystem::path _originalCwd;
    std::filesystem::path _tempRoot;

    void SetUp() override
    {
        _originalCwd = std::filesystem::current_path();
        _tempRoot    = std::filesystem::temp_directory_path() /
                    std::filesystem::path("ya-fxaa-config-test-" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()) + "-" +
                                          std::to_string(::testing::UnitTest::GetInstance()->current_test_info()->line()));
        std::filesystem::remove_all(_tempRoot);
        std::filesystem::create_directories(_tempRoot);
        std::filesystem::current_path(_tempRoot);

        VirtualFileSystem::init();
        ConfigManager::get().init();
        ConfigManager::get().openDocument("runtime",
                                          "Engine/Saved/Config/Runtime.json",
                                          {.bPersistIfMissing = false, .bReadOnly = false});
    }

    void TearDown() override
    {
        ConfigManager::get().shutdown();
        std::filesystem::current_path(_originalCwd);
        std::filesystem::remove_all(_tempRoot);
    }
};

TEST(PostProcessingFxaaTest, DefaultsKeepAntialiasingOffWithNeutralParameters)
{
    // Whether FXAA runs is the pipeline's anti-aliasing mode, and Off is its
    // shipped value; the state only carries the effect's tuning.
    EXPECT_EQ(RenderPipelineSettings{}.antiAliasing, EAntiAliasing::Off);
    const PostProcessingState state;
    EXPECT_FLOAT_EQ(state.fxaaSubpixelQuality, 0.75f);
    EXPECT_FLOAT_EQ(state.fxaaEdgeThreshold, 0.125f);
}

TEST(PostProcessingFxaaTest, AntialiasingParametersAreNotAGrade)
{
    PostProcessingState state;
    state.fxaaSubpixelQuality = 0.25f;
    state.fxaaEdgeThreshold   = 0.3f;

    // Grading off keeps the display encoding; FXAA's tuning is display quality
    // too, so it stays with it instead of being swept away with the look stages.
    EXPECT_FLOAT_EQ(state.withoutGrading().fxaaSubpixelQuality, 0.25f);
    EXPECT_FLOAT_EQ(state.withoutGrading().fxaaEdgeThreshold, 0.3f);

    // A direct look-field edit must not reshape the antialias mode's tuning.
    state.bEnableBloom = true;
    EXPECT_FLOAT_EQ(state.fxaaSubpixelQuality, 0.25f);
    EXPECT_FLOAT_EQ(state.fxaaEdgeThreshold, 0.3f);
}

TEST(PostProcessingFxaaTest, FinalizeStaysOnePassWithoutAReadyProcessor)
{
    PostProcessingStage stage;
    // Graph building only needs the processor to exist; the draw is in the
    // execute lambda, and this graph is never executed.
    stage._postProcessor = makeShared<BasicPostprocessing>();
    // AA asked for, but no FXAA processor was ever init'd: finalize must still
    // hand its own result straight out rather than leaving an unwritten target.
    stage.setAntiAliasing(EAntiAliasing::FXAA);

    RenderGraph graph;
    const auto  input  = createTestTexture(graph, "fxaa.test.input");
    const auto  output = createTestTexture(graph, "fxaa.test.output");
    const auto  result = stage.appendFinalizeGraphPasses(
        graph,
        PostProcessingStage::FinalizePassParams{
            .input       = input,
            .output      = output,
            .inputExtent = Extent2D{.width = 64, .height = 64},
            .viewId      = 3,
        });

    EXPECT_EQ(graph.getPasses().size(), 1u);
    EXPECT_EQ(result.index, output.index);
}

TEST_F(PostProcessingFxaaConfigTest, RuntimeKeysLoadAndSave)
{
    auto& config = ConfigManager::get();
    // The on/off switch is not here any more (see aa_settings); these are the
    // effect's parameters.
    config.set("runtime", "render.postprocess.fxaa.subpixelQuality", 0.4f);
    config.set("runtime", "render.postprocess.fxaa.edgeThreshold", 0.2f);

    const PostProcessingState loaded = postprocess_settings::loadRuntimeSettings(PostProcessingState{});
    EXPECT_FLOAT_EQ(loaded.fxaaSubpixelQuality, 0.4f);
    EXPECT_FLOAT_EQ(loaded.fxaaEdgeThreshold, 0.2f);

    PostProcessingState saved;
    saved.fxaaSubpixelQuality = 0.5f;
    saved.fxaaEdgeThreshold   = 0.3f;
    postprocess_settings::saveRuntimeSettings(saved);

    EXPECT_FLOAT_EQ(config.getOr<float>("runtime", "render.postprocess.fxaa.subpixelQuality", 0.0f), 0.5f);
    EXPECT_FLOAT_EQ(config.getOr<float>("runtime", "render.postprocess.fxaa.edgeThreshold", 0.0f), 0.3f);
}

} // namespace
} // namespace ya

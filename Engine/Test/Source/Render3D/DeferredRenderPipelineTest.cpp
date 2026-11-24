#include "Render3D/Deferred/DeferredRenderPipeline.h"
#include "Render3D/Deferred/DeferredFrameGraphPasses.h"
#include "Render3D/Common/SceneFamilyResources.h"

#include "Core/Config/ConfigManager.h"
#include "Core/System/VirtualFileSystem.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <limits>
#include <string>

namespace ya
{

class DeferredRenderPipelineTestAccess
{
  public:
    static void applyPendingSettings(DeferredRenderPipeline& pipeline)
    {
        pipeline.applyPendingSettings();
    }

    static void loadPersistentSettings(DeferredRenderPipeline& pipeline)
    {
        pipeline.loadPersistentSettings();
    }

    /// Attach a bare stage so a test can watch a settings round-trip land on it
    /// without a render backend behind the pipeline.
    static void attachSSAOStage(DeferredRenderPipeline& pipeline, stdptr<SSAOStage> stage)
    {
        pipeline._ssaoStage = std::move(stage);
    }

};

class DeferredFrameResourceSetTestAccess
{
  public:
    static std::optional<uint32_t> calculateSkinningCapacity(
        uint32_t currentCapacity,
        uint32_t paletteCount)
    {
        return calculateSceneFamilySkinningCapacity(currentCapacity, paletteCount);
    }
};

namespace
{

class DeferredRenderPipelineSettingsTest : public ::testing::Test
{
  protected:
    std::filesystem::path _originalCwd;
    std::filesystem::path _tempRoot;

    void SetUp() override
    {
        _originalCwd = std::filesystem::current_path();
        _tempRoot    = std::filesystem::temp_directory_path() /
                    std::filesystem::path("ya-deferred-settings-test-" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()) + "-" +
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

TEST(DeferredRenderPipelineTest, SettingsCommandsApplyLatestSnapshotAtFrameBoundary)
{
    DeferredRenderPipeline pipeline;

    auto first = pipeline.buildSettingsSnapshot();
    first.bReverseViewportY           = false;
    first.bSSAOEnabled                = false;
    first.ssaoRadius                  = 0.2f;
    first.ssaoBias                    = 0.01f;
    first.bPBRDiffuseIBL              = false;
    first.postProcessing.bEnableBloom = true;
    first.shadow                      = ShadowSettings::fromQuality(EShadowQuality::Low);
    pipeline.requestSettings(first);

    auto latest = pipeline.buildSettingsSnapshot();
    latest.bReverseViewportY              = false;
    latest.bSSAOEnabled                   = true;
    latest.ssaoRadius                     = 1.5f;
    latest.ssaoPower                      = 2.0f;
    latest.ssaoIntensity                  = 3.0f;
    latest.bPBRDiffuseIBL                 = false;
    latest.bPBRSpecularIBL                = false;
    latest.postProcessing.bEnableInversion = true;
    latest.postProcessing.bEnableBloom  = false;
    latest.shadow                       = ShadowSettings::fromQuality(EShadowQuality::Ultra);
    pipeline.requestSettings(latest);

    const auto beforeApply = pipeline.buildSettingsSnapshot();
    EXPECT_TRUE(beforeApply.bReverseViewportY);
    EXPECT_TRUE(beforeApply.bSSAOEnabled);
    EXPECT_FLOAT_EQ(beforeApply.ssaoRadius, 0.6f);
    EXPECT_TRUE(beforeApply.bPBRDiffuseIBL);
    EXPECT_TRUE(beforeApply.bPBRSpecularIBL);
    EXPECT_FALSE(beforeApply.postProcessing.bEnableInversion);
    EXPECT_EQ(beforeApply.shadow.quality, EShadowQuality::Off);

    const auto pending = pipeline.resolveSettings();
    EXPECT_FALSE(pending.bReverseViewportY);
    EXPECT_TRUE(pending.bSSAOEnabled);
    EXPECT_FLOAT_EQ(pending.ssaoRadius, 1.5f);
    EXPECT_FALSE(pending.bPBRDiffuseIBL);
    EXPECT_FALSE(pending.bPBRSpecularIBL);

    DeferredRenderPipelineTestAccess::applyPendingSettings(pipeline);

    const auto afterApply = pipeline.buildSettingsSnapshot();
    EXPECT_FALSE(afterApply.bReverseViewportY);
    EXPECT_TRUE(afterApply.bSSAOEnabled);
    EXPECT_FLOAT_EQ(afterApply.ssaoRadius, 1.5f);
    EXPECT_FLOAT_EQ(afterApply.ssaoPower, 2.0f);
    EXPECT_FLOAT_EQ(afterApply.ssaoIntensity, 3.0f);
    EXPECT_FALSE(afterApply.bPBRDiffuseIBL);
    EXPECT_FALSE(afterApply.bPBRSpecularIBL);
    EXPECT_TRUE(afterApply.postProcessing.bEnableInversion);
    EXPECT_FALSE(afterApply.postProcessing.bEnableBloom);
    EXPECT_EQ(afterApply.shadow.quality, EShadowQuality::Ultra);
}

/// Grading and the look it applies are two questions with one writer each.
/// Switching grading off must not erase what the settings said the look is --
/// that is what makes the switch safe for automation to drive, and it is why
/// automation states the switch instead of poking the pipeline's stage.
TEST(DeferredRenderPipelineTest, GradingSwitchIsSeparateFromTheAuthoredLook)
{
    DeferredRenderPipeline pipeline;

    auto settings                            = pipeline.buildSettingsSnapshot();
    settings.postProcessing.bEnableBloom     = true;
    settings.postProcessing.toneMappingCurve = PostProcessingState::EToneMappingCurve::Uncharted2;
    pipeline.requestSettings(settings);
    DeferredRenderPipelineTestAccess::applyPendingSettings(pipeline);

    EXPECT_TRUE(pipeline.isGradingEnabled());
    pipeline.setGradingEnabled(false);
    EXPECT_FALSE(pipeline.isGradingEnabled());

    // The look survived the switch: turning grading back on restores it rather
    // than starting from "everything authored here was cleared".
    const RenderPipelineSettings applied = pipeline.resolveSettings();
    EXPECT_TRUE(applied.postProcessing.bEnableBloom);
    EXPECT_EQ(applied.postProcessing.toneMappingCurve, PostProcessingState::EToneMappingCurve::Uncharted2);

    pipeline.setGradingEnabled(true);
    EXPECT_TRUE(pipeline.isGradingEnabled());
    EXPECT_TRUE(pipeline.resolveSettings().postProcessing.bEnableBloom);
}

TEST(DeferredFrameResourceSetTest, SkinningCapacityStartsSmallGrowsAndRejectsOverflow)
{
    const auto initialCapacity =
        DeferredFrameResourceSetTestAccess::calculateSkinningCapacity(0, 0);
    ASSERT_TRUE(initialCapacity.has_value());
    EXPECT_EQ(*initialCapacity, 16u);

    const auto grownCapacity =
        DeferredFrameResourceSetTestAccess::calculateSkinningCapacity(16, 17);
    ASSERT_TRUE(grownCapacity.has_value());
    EXPECT_EQ(*grownCapacity, 32u);

    constexpr uint32_t maxPaletteCount = std::numeric_limits<uint32_t>::max() / sizeof(RenderSkinningPalette);
    EXPECT_FALSE(
        DeferredFrameResourceSetTestAccess::calculateSkinningCapacity(
            maxPaletteCount,
            maxPaletteCount + 1u)
            .has_value());
}

TEST(DeferredFrameGraphResourcesTest, KeepsOptionalInputsExplicitAndHandlesFrameLocal)
{
    DeferredFrameGraphResources resources{};

    EXPECT_FALSE(resources.buffers.ssaoFrame.has_value());
    EXPECT_FALSE(resources.textures.ssao.has_value());
    EXPECT_FALSE(resources.textures.environmentCubemap.has_value());
    EXPECT_FALSE(resources.textures.shadowDepth.has_value());
    EXPECT_FALSE(resources.textures.postprocessOutput.has_value());
    EXPECT_FALSE(resources.passes.shadow.shadowDepth.has_value());

    resources.buffers.frame = RGBufferHandle{.index = 2, .generation = 7};
    resources.textures.gBufferColors[0] = RGTextureHandle{.index = 3, .generation = 9};
    resources.textures.ssao = RGTextureHandle{.index = 4, .generation = 11};
    resources.passes.gBuffer = RGPassHandle{.index = 5, .generation = 13};

    EXPECT_TRUE(resources.buffers.frame.isValid());
    EXPECT_TRUE(resources.textures.gBufferColors[0].isValid());
    ASSERT_TRUE(resources.textures.ssao.has_value());
    EXPECT_EQ(resources.textures.ssao->index, 4u);
    ASSERT_TRUE(resources.passes.gBuffer.has_value());
    EXPECT_EQ(resources.passes.gBuffer->generation, 13u);
}

TEST(DeferredGBufferPassParamsTest, DefaultsAreEmptyAndHandlesRemainFrameLocal)
{
    DeferredGBufferPassParams params{};

    EXPECT_FALSE(params.frame.handle.isValid());
    EXPECT_FALSE(params.light.handle.isValid());
    EXPECT_FALSE(params.skinning.isValid());
    EXPECT_EQ(params.frame.range.offset, 0u);
    EXPECT_EQ(params.frame.range.size, 0u);
    EXPECT_EQ(params.layerCount, 1u);
    EXPECT_FALSE(params.frameAndLightDescriptorSet);
    EXPECT_FALSE(params.skinningDescriptorSet);
    for (const auto& color : params.gBufferColors) {
        EXPECT_FALSE(color.isValid());
    }
    EXPECT_FALSE(params.gBufferDepth.isValid());

    params.frame.handle = RGBufferHandle{.index = 2, .generation = 7};
    params.frame.range  = RGBufferRange{.offset = 256, .size = 128};
    params.light.handle = RGBufferHandle{.index = 3, .generation = 8};
    params.skinning     = RGBufferHandle{.index = 4, .generation = 9};
    params.gBufferColors[0] = RGTextureHandle{.index = 5, .generation = 10};
    params.gBufferDepth     = RGTextureHandle{.index = 6, .generation = 11};
    params.renderArea       = Rect2D{.pos = {0, 0}, .extent = {1920, 1080}};

    EXPECT_TRUE(params.frame.handle.isValid());
    EXPECT_EQ(params.frame.range.offset, 256u);
    EXPECT_EQ(params.frame.range.size, 128u);
    EXPECT_TRUE(params.light.handle.isValid());
    EXPECT_TRUE(params.skinning.isValid());
    EXPECT_TRUE(params.gBufferColors[0].isValid());
    EXPECT_TRUE(params.gBufferDepth.isValid());
    EXPECT_EQ(params.renderArea.extent.x, 1920);
    EXPECT_EQ(params.renderArea.extent.y, 1080);
}

TEST(DeferredPassParamsTest, SSAOAndLightDefaultsAreEmptyAndHandlesRemainFrameLocal)
{
    DeferredSSAOPassParams ssao{};
    EXPECT_FALSE(ssao.frame.isValid());
    EXPECT_FALSE(ssao.albedo.isValid());
    EXPECT_FALSE(ssao.normal.isValid());
    EXPECT_FALSE(ssao.depth.isValid());
    EXPECT_FALSE(ssao.output.isValid());
    EXPECT_EQ(ssao.frameRange.offset, 0u);
    EXPECT_EQ(ssao.frameRange.size, 0u);
    EXPECT_FALSE(ssao.frameDescriptorSet);
    EXPECT_FALSE(ssao.inputDescriptorSet);
    EXPECT_EQ(ssao.viewId, 0u);

    ssao.frame  = RGBufferHandle{.index = 1, .generation = 2};
    ssao.albedo = RGTextureHandle{.index = 3, .generation = 4};
    EXPECT_TRUE(ssao.frame.isValid());
    EXPECT_TRUE(ssao.albedo.isValid());

    DeferredLightPassParams light{};
    EXPECT_FALSE(light.frame.handle.isValid());
    EXPECT_FALSE(light.light.handle.isValid());
    EXPECT_FALSE(light.gBufferDepth.isValid());
    EXPECT_FALSE(light.ssao.has_value());
    EXPECT_FALSE(light.viewColor.isValid());
    EXPECT_FALSE(light.gBufferTextureDescriptorSet);
    EXPECT_FALSE(light.shadowDescriptorSet);
    EXPECT_EQ(light.layerCount, 1u);
    for (const auto& color : light.gBufferColors) {
        EXPECT_FALSE(color.isValid());
    }

    light.frame.handle      = RGBufferHandle{.index = 5, .generation = 6};
    light.gBufferColors[0]  = RGTextureHandle{.index = 7, .generation = 8};
    light.gBufferDepth      = RGTextureHandle{.index = 8, .generation = 9};
    light.ssao              = RGTextureHandle{.index = 9, .generation = 10};
    EXPECT_TRUE(light.frame.handle.isValid());
    EXPECT_TRUE(light.gBufferColors[0].isValid());
    EXPECT_TRUE(light.gBufferDepth.isValid());
    ASSERT_TRUE(light.ssao.has_value());
    EXPECT_EQ(light.ssao->index, 9u);
}

TEST(DeferredPassParamsTest, SkyboxOverlayDefaultsAreEmptyAndCallbacksRemainExplicit)
{
    DeferredSkyboxPassParams skybox{};
    EXPECT_FALSE(skybox.frame.handle.isValid());
    EXPECT_FALSE(skybox.viewColor.isValid());
    EXPECT_FALSE(skybox.depth.isValid());
    EXPECT_EQ(skybox.layerCount, 1u);
    EXPECT_FALSE(skybox.skybox.bAvailable);
    EXPECT_FALSE(skybox.skybox.frameDescriptorSet);
    EXPECT_FALSE(skybox.skybox.descriptorSet);
    EXPECT_EQ(skybox.skybox.mesh, nullptr);

    DeferredForwardTransparentPassParams transparent{};
    EXPECT_FALSE(transparent.color.isValid());
    EXPECT_FALSE(transparent.depth.isValid());
    EXPECT_EQ(transparent.layerCount, 1u);
    EXPECT_TRUE(transparent.overlay.billboards.empty());
    EXPECT_TRUE(transparent.overlay.directionGizmos.empty());

}

TEST(PostProcessingStageTest, FinalizeParamsDefaultsStayEmpty)
{
    PostProcessingStage::FinalizePassParams params{};
    EXPECT_FALSE(params.input.isValid());
    EXPECT_FALSE(params.output.isValid());
    EXPECT_EQ(params.inputExtent.width, 0u);
    EXPECT_EQ(params.inputExtent.height, 0u);
    EXPECT_FALSE(params.bOutputIsSRGB);
    EXPECT_EQ(params.postContext, nullptr);
    EXPECT_EQ(params.viewId, 0u);
    EXPECT_EQ(params.toneMap.input.set, DescriptorSetHandle{});
}

TEST(PostProcessingStageTest, BloomAndFinalizeViewIdsStayIndependent)
{
    BloomPostprocessing::RenderDesc bloom{};
    EXPECT_EQ(bloom.viewId, 0u);
    bloom.viewId = 11;

    PostProcessingStage::FinalizePassParams finalize{};
    finalize.viewId = 12;

    BasicPostprocessing::RenderDesc toneMap{};
    EXPECT_EQ(toneMap.viewId, 0u);
    EXPECT_EQ(toneMap.toneMap.input.set, DescriptorSetHandle{});
    toneMap.viewId = bloom.viewId;

    EXPECT_EQ(bloom.viewId, 11u);
    EXPECT_EQ(finalize.viewId, 12u);
    EXPECT_EQ(toneMap.viewId, 11u);
    EXPECT_NE(bloom.viewId, finalize.viewId);
}

/// The blur used to be a runtime-config-only switch read inside the stage. It is
/// a settings field now, so the two directions have to hold: settings beat the
/// stored default on the way in, and the snapshot reports what the stage is
/// actually doing on the way out.
TEST(DeferredRenderPipelineTest, SSAOBlurSwitchRoundTripsThroughSettingsAndStage)
{
    DeferredRenderPipeline pipeline;
    auto                   stage = std::make_shared<SSAOStage>();
    DeferredRenderPipelineTestAccess::attachSSAOStage(pipeline, stage);

    // Shipped default: off, which is the image every existing baseline was taken on.
    EXPECT_FALSE(stage->isBlurEnabled());
    EXPECT_FALSE(pipeline.buildSettingsSnapshot().bSSAOBlurEnabled);

    auto settings              = pipeline.buildSettingsSnapshot();
    settings.bSSAOBlurEnabled  = true;
    pipeline.requestSettings(settings);

    // A requested value is not live until the frame boundary applies it.
    EXPECT_FALSE(pipeline.buildSettingsSnapshot().bSSAOBlurEnabled);
    EXPECT_TRUE(pipeline.resolveSettings().bSSAOBlurEnabled);

    DeferredRenderPipelineTestAccess::applyPendingSettings(pipeline);
    EXPECT_TRUE(stage->isBlurEnabled());
    EXPECT_TRUE(pipeline.buildSettingsSnapshot().bSSAOBlurEnabled);

    // And back off again through the same seam.
    auto off = pipeline.buildSettingsSnapshot();
    off.bSSAOBlurEnabled = false;
    pipeline.requestSettings(off);
    DeferredRenderPipelineTestAccess::applyPendingSettings(pipeline);
    EXPECT_FALSE(stage->isBlurEnabled());
    EXPECT_FALSE(pipeline.buildSettingsSnapshot().bSSAOBlurEnabled);
}

/// TAA is the same shape: a requested value is not live until the frame
/// boundary, and the snapshot reports what the pipeline would actually do.
TEST(DeferredRenderPipelineTest, TAASwitchAndBlendRoundTripThroughSettings)
{
    DeferredRenderPipeline pipeline;

    // Shipped default: off, which is the image every existing baseline was taken on.
    EXPECT_EQ(pipeline.buildSettingsSnapshot().antiAliasing, EAntiAliasing::Off);
    EXPECT_FLOAT_EQ(pipeline.buildSettingsSnapshot().taaHistoryBlend, 0.9f);

    auto settings                 = pipeline.buildSettingsSnapshot();
    settings.antiAliasing         = EAntiAliasing::TAA;
    settings.taaHistoryBlend      = 0.8f;
    settings.taaVarianceClipGamma = 2.0f;
    pipeline.requestSettings(settings);

    EXPECT_EQ(pipeline.buildSettingsSnapshot().antiAliasing, EAntiAliasing::Off);
    EXPECT_EQ(pipeline.resolveSettings().antiAliasing, EAntiAliasing::TAA);

    DeferredRenderPipelineTestAccess::applyPendingSettings(pipeline);
    const auto applied = pipeline.buildSettingsSnapshot();
    EXPECT_EQ(applied.antiAliasing, EAntiAliasing::TAA);
    EXPECT_FLOAT_EQ(applied.taaHistoryBlend, 0.8f);
    EXPECT_FLOAT_EQ(applied.taaVarianceClipGamma, 2.0f);

    // One value moves both ways: FXAA after TAA is a different mode, not a second
    // switch left on.
    auto fxaa         = pipeline.buildSettingsSnapshot();
    fxaa.antiAliasing = EAntiAliasing::FXAA;
    pipeline.requestSettings(fxaa);
    DeferredRenderPipelineTestAccess::applyPendingSettings(pipeline);
    EXPECT_EQ(pipeline.buildSettingsSnapshot().antiAliasing, EAntiAliasing::FXAA);

    auto off         = pipeline.buildSettingsSnapshot();
    off.antiAliasing = EAntiAliasing::Off;
    pipeline.requestSettings(off);
    DeferredRenderPipelineTestAccess::applyPendingSettings(pipeline);
    EXPECT_EQ(pipeline.buildSettingsSnapshot().antiAliasing, EAntiAliasing::Off);
}

TEST(SSAOStageTest, BlurSwitchStartsOffWithoutAPipeline)
{
    SSAOStage stage;
    EXPECT_FALSE(stage.isBlurEnabled());
    stage.setBlurEnabled(true);
    EXPECT_TRUE(stage.isBlurEnabled());
}

TEST(SSAOStageTest, BuildsFrameDataWithoutOwningGpuResources)
{
    SSAOStage stage;
    stage.setSettings(1.25f, 0.04f, 1.75f, 2.0f, false);

    // The stage reads the camera packet now, so the fixture has to supply one --
    // and supplying only the View is exactly what the stage no longer accepts.
    RenderStageContext ctx{
        .camera = ViewCameraData{
            .view           = glm::mat4(1.0f),
            .projection     = glm::mat4(2.0f),
            .viewProjection = glm::mat4(2.0f),
            .viewExtent     = {.width = 640, .height = 480},
        },
        .viewExtent = {.width = 640, .height = 480},
    };

    const auto payload = stage.buildFrameData(ctx);
    EXPECT_EQ(payload.screenResolution.x, 640);
    EXPECT_EQ(payload.screenResolution.y, 480);
    EXPECT_FLOAT_EQ(payload.radius, 1.25f);
    EXPECT_FLOAT_EQ(payload.bias, 0.04f);
    EXPECT_FLOAT_EQ(payload.power, 1.75f);
    EXPECT_FLOAT_EQ(payload.intensity, 2.0f);
    EXPECT_EQ(payload.reverseY, 0u);
    EXPECT_FLOAT_EQ(payload.projectMat[0][0], 2.0f);
    EXPECT_FLOAT_EQ(payload.invProjectMat[0][0], 0.5f);
}

TEST(ViewOverlayStageTest, BuildsSkyboxFrameDataWithoutCameraTranslation)
{
    ViewOverlayStage stage;

    ViewCameraData camera{};
    camera.projection = glm::mat4(2.0f);
    camera.view       = glm::mat4(1.0f);
    camera.view[3]    = glm::vec4(5.0f, 6.0f, 7.0f, 1.0f);
    camera.viewExtent = {.width = 1, .height = 1};
    RenderStageContext ctx{
        .camera = camera,
    };

    const auto payload = stage.buildSkyboxFrameData(ctx);
    EXPECT_FLOAT_EQ(payload.proj[0][0], 2.0f);
    EXPECT_FLOAT_EQ(payload.view[3][0], 0.0f);
    EXPECT_FLOAT_EQ(payload.view[3][1], 0.0f);
    EXPECT_FLOAT_EQ(payload.view[3][2], 0.0f);
    EXPECT_FLOAT_EQ(payload.view[3][3], 1.0f);
}

TEST_F(DeferredRenderPipelineSettingsTest, PersistentShadowSettingsSeedFirstFrameState)
{
    ConfigManager::get().set("runtime", "render.deferred.shadow.enableShadowMapping", true);
    ConfigManager::get().set("runtime", "render.deferred.shadow.quality", static_cast<int>(EShadowQuality::Ultra));

    ShadowSettings runtimeShadowSettings = ShadowSettings::fromQuality(EShadowQuality::Low);
    DeferredRenderPipeline pipeline;
    pipeline._shadowSettings = &runtimeShadowSettings;

    DeferredRenderPipelineTestAccess::loadPersistentSettings(pipeline);

    EXPECT_EQ(runtimeShadowSettings.quality, EShadowQuality::Ultra);
    EXPECT_EQ(pipeline.buildSettingsSnapshot().shadow.quality, EShadowQuality::Ultra);
}

/// The runtime config key is the switch's startup default, not its owner: a
/// stored true survives until settings say otherwise, and an absent key means off.
TEST_F(DeferredRenderPipelineSettingsTest, PersistentSSAOBlurSeedsSnapshot)
{
    DeferredRenderPipeline pipeline;
    DeferredRenderPipelineTestAccess::loadPersistentSettings(pipeline);
    EXPECT_FALSE(pipeline.buildSettingsSnapshot().bSSAOBlurEnabled);

    ConfigManager::get().set("runtime", "render.deferred.ssao.blur", true);
    DeferredRenderPipelineTestAccess::loadPersistentSettings(pipeline);
    EXPECT_TRUE(pipeline.buildSettingsSnapshot().bSSAOBlurEnabled);

    // Settings win over the stored default from the frame they are applied on.
    auto settings             = pipeline.buildSettingsSnapshot();
    settings.bSSAOBlurEnabled = false;
    pipeline.requestSettings(settings);
    DeferredRenderPipelineTestAccess::applyPendingSettings(pipeline);
    EXPECT_FALSE(pipeline.buildSettingsSnapshot().bSSAOBlurEnabled);
}

/// The runtime config keys are the switch's startup default: a stored true
/// survives until settings say otherwise, and an absent key means off.
TEST_F(DeferredRenderPipelineSettingsTest, PersistentTAASeedsSnapshot)
{
    DeferredRenderPipeline pipeline;
    DeferredRenderPipelineTestAccess::loadPersistentSettings(pipeline);
    EXPECT_EQ(pipeline.buildSettingsSnapshot().antiAliasing, EAntiAliasing::Off);
    EXPECT_FLOAT_EQ(pipeline.buildSettingsSnapshot().taaHistoryBlend, 0.9f);

    // The mode key, plus the tuning that stayed its own keys.
    ConfigManager::get().set("runtime", "render.antialiasing", std::string("taa"));
    ConfigManager::get().set("runtime", "render.deferred.taa.historyBlend", 0.75f);
    ConfigManager::get().set("runtime", "render.deferred.taa.varianceClipGamma", 1.75f);

    DeferredRenderPipelineTestAccess::loadPersistentSettings(pipeline);
    const auto snapshot = pipeline.buildSettingsSnapshot();
    EXPECT_EQ(snapshot.antiAliasing, EAntiAliasing::TAA);
    EXPECT_FLOAT_EQ(snapshot.taaHistoryBlend, 0.75f);
    EXPECT_FLOAT_EQ(snapshot.taaVarianceClipGamma, 1.75f);
}

TEST_F(DeferredRenderPipelineSettingsTest, PersistentPostProcessAndDeferredExtrasSeedSnapshot)
{
    ConfigManager::get().set("runtime", "render.postprocess.bloom.enabled", true);
    ConfigManager::get().set("runtime", "render.postprocess.basic.tonemapping.exposure", 1.25f);
    ConfigManager::get().set("runtime", "render.deferred.ssaoEnabled", false);
    ConfigManager::get().set("runtime", "render.deferred.ssao.radius", 1.5f);
    ConfigManager::get().set("runtime", "render.deferred.light.enablePBRDiffuseIBL", false);
    ConfigManager::get().set("runtime", "render.deferred.light.enablePBRSpecularIBL", false);
    // The flip is a backend convention now: an old file that says false must not
    // move it, because a frame disagreeing with it is broken, not merely different.
    ConfigManager::get().set("runtime", "render.deferred.reverseViewportY", false);
    ConfigManager::get().set("runtime", "render.deferred.ssrEnabled", true);
    ConfigManager::get().set("runtime", "render.deferred.ssr.maxDistance", 12.0f);
    ConfigManager::get().set("runtime", "render.deferred.ssr.thickness", 0.5f);
    ConfigManager::get().set("runtime", "render.deferred.ssr.intensity", 2.0f);
    ConfigManager::get().set("runtime", "render.deferred.ssr.fadeEdge", 0.25f);
    ConfigManager::get().set("runtime", "render.deferred.ssr.stepCount", 40.0f);

    DeferredRenderPipeline pipeline;
    DeferredRenderPipelineTestAccess::loadPersistentSettings(pipeline);

    const auto snapshot = pipeline.buildSettingsSnapshot();
    EXPECT_TRUE(snapshot.postProcessing.bEnableBloom);
    EXPECT_FLOAT_EQ(snapshot.postProcessing.exposure, 1.25f);
    EXPECT_FALSE(snapshot.bSSAOEnabled);
    EXPECT_FLOAT_EQ(snapshot.ssaoRadius, 1.5f);
    EXPECT_FALSE(snapshot.bPBRDiffuseIBL);
    EXPECT_FALSE(snapshot.bPBRSpecularIBL);
    EXPECT_TRUE(snapshot.bReverseViewportY);
    EXPECT_TRUE(snapshot.bSSREnabled);
    EXPECT_FLOAT_EQ(snapshot.ssrMaxDistance, 12.0f);
    EXPECT_FLOAT_EQ(snapshot.ssrThickness, 0.5f);
    EXPECT_FLOAT_EQ(snapshot.ssrIntensity, 2.0f);
    EXPECT_FLOAT_EQ(snapshot.ssrFadeEdge, 0.25f);
    EXPECT_FLOAT_EQ(snapshot.ssrStepCount, 40.0f);
}

} // namespace
} // namespace ya

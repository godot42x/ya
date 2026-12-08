#include "GameRuntime/Lifecycle/AppAutomation.h"

#include "Render3D/EnvironmentLighting/EnvironmentLightingProcessor.h"

#include "Core/Config/ConfigManager.h"
#include "Core/Log.h"
#include "Core/Profiling/Profiling.h"
#include "Core/System/VirtualFileSystem.h"
#include "GameRuntime/App.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace ya
{
namespace
{

constexpr const char* DEFAULT_AUTOMATION_CONFIG_PATH = "Engine/Saved/Config/Automation.json";
constexpr const char* CUSTOM_AUTOMATION_CONFIG_PATH  = "Engine/Saved/Config/Automation.custom.json";

class AppAutomationConfigTest : public ::testing::Test
{
  protected:
    std::filesystem::path _originalCwd;
    std::filesystem::path _tempRoot;

    void SetUp() override
    {
        _originalCwd = std::filesystem::current_path();
        _tempRoot    = std::filesystem::temp_directory_path() /
                    std::filesystem::path("ya-app-automation-config-test-" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()) + "-" +
                                          std::to_string(::testing::UnitTest::GetInstance()->current_test_info()->line()));

        std::filesystem::remove_all(_tempRoot);
        std::filesystem::create_directories(_tempRoot);
        std::filesystem::current_path(_tempRoot);

        VirtualFileSystem::init();
        Logger::init();
        ConfigManager::get().init();
    }

    void TearDown() override
    {
        ConfigManager::get().shutdown();
        Logger::shutdown();
        std::filesystem::current_path(_originalCwd);
        std::error_code error;
        std::filesystem::remove_all(_tempRoot, error);
        EXPECT_FALSE(error) << "temp root could not be removed: " << error.message();
    }

    static void writeJsonFile(const std::filesystem::path& path, std::string_view content)
    {
        std::filesystem::create_directories(path.parent_path());
        std::ofstream stream(path);
        ASSERT_TRUE(stream.is_open());
        stream << content;
        stream.close();
    }

    void writeAutomationConfig(const std::string& relativePath, std::string_view content)
    {
        writeJsonFile(_tempRoot / relativePath, content);
    }

    static void initDesc(AppDesc& desc, std::vector<std::string> args)
    {
        std::vector<char*> argv;
        argv.reserve(args.size());
        for (std::string& arg : args) {
            argv.push_back(arg.data());
        }
        desc.init(static_cast<int>(argv.size()), argv.data());
    }
};

TEST_F(AppAutomationConfigTest, LoadConfigUsesExplicitAutomationConfigPath)
{
    writeAutomationConfig(DEFAULT_AUTOMATION_CONFIG_PATH,
                          R"({
  "screenshot": { "target": "viewport" },
  "profile": {
    "cpu": { "enabled": false, "output": "default.cpu.json" },
    "sessionName": "DefaultSession",
    "gpu": { "renderdoc": false, "outputDir": "Engine/Saved/RenderDocDefault" }
  },
  "shadow": { "quality": "low", "directionalEnabled": false }
})");
    writeAutomationConfig(CUSTOM_AUTOMATION_CONFIG_PATH,
                          R"({
  "screenshot": { "target": "presentation" },
  "profile": {
    "cpu": { "enabled": true, "output": "custom.cpu.json" },
    "sessionName": "CustomSession",
    "gpu": { "renderdoc": true, "outputDir": "Engine/Saved/RenderDocCustom" }
  },
  "shadow": { "quality": "ultra", "directionalEnabled": true }
})");

    AppDesc appDesc;
    appDesc.automation.configPath = CUSTOM_AUTOMATION_CONFIG_PATH;

    AppAutomation::loadConfig(appDesc);
    AppAutomation::applyStartupOverrides(appDesc);

    ASSERT_TRUE(ConfigManager::get().hasDocument("automation"));
    const auto* automationDoc = ConfigManager::get().findDocument("automation");
    ASSERT_NE(automationDoc, nullptr);
    EXPECT_EQ(automationDoc->path, CUSTOM_AUTOMATION_CONFIG_PATH);

    EXPECT_TRUE(appDesc.profiling.bCpuProfileEnabled);
    ASSERT_TRUE(appDesc.profiling.cpuProfileOutputPath.has_value());
    EXPECT_EQ(*appDesc.profiling.cpuProfileOutputPath, "custom.cpu.json");
    EXPECT_EQ(appDesc.profiling.profileSessionName, "CustomSession");

    EXPECT_TRUE(appDesc.automation.renderDocCapture);
    EXPECT_EQ(appDesc.renderDocCaptureOutputDir, "Engine/Saved/RenderDocCustom");
    EXPECT_EQ(appDesc.automation.screenshotTarget, EAutomationScreenshotTarget::Presentation);
    ASSERT_TRUE(appDesc.automation.shadow.quality.has_value());
    EXPECT_EQ(*appDesc.automation.shadow.quality, EShadowQuality::Ultra);
    ASSERT_TRUE(appDesc.automation.shadow.directionalEnabled.has_value());
    EXPECT_TRUE(*appDesc.automation.shadow.directionalEnabled);
}

TEST_F(AppAutomationConfigTest, LoadConfigDefaultsToStandardAutomationConfigPath)
{
    writeAutomationConfig(DEFAULT_AUTOMATION_CONFIG_PATH,
                          R"({
  "screenshot": { "target": "presentation", "frame": 1500 },
  "profile": {
    "cpu": { "enabled": true, "output": "default.cpu.json" },
    "sessionName": "DefaultSession",
    "gpu": { "renderdoc": true, "outputDir": "Engine/Saved/RenderDocDefault" }
  },
  "shadow": { "quality": "high", "directionalEnabled": true }
})");

    AppDesc appDesc;

    AppAutomation::loadConfig(appDesc);
    AppAutomation::applyStartupOverrides(appDesc);

    ASSERT_TRUE(ConfigManager::get().hasDocument("automation"));
    const auto* automationDoc = ConfigManager::get().findDocument("automation");
    ASSERT_NE(automationDoc, nullptr);
    EXPECT_EQ(automationDoc->path, DEFAULT_AUTOMATION_CONFIG_PATH);

    EXPECT_TRUE(appDesc.profiling.bCpuProfileEnabled);
    ASSERT_TRUE(appDesc.profiling.cpuProfileOutputPath.has_value());
    EXPECT_EQ(*appDesc.profiling.cpuProfileOutputPath, "default.cpu.json");
    EXPECT_EQ(appDesc.profiling.profileSessionName, "DefaultSession");

    EXPECT_TRUE(appDesc.automation.renderDocCapture);
    EXPECT_EQ(appDesc.renderDocCaptureOutputDir, "Engine/Saved/RenderDocDefault");
    EXPECT_EQ(appDesc.automation.screenshotTarget, EAutomationScreenshotTarget::Presentation);
    EXPECT_EQ(appDesc.automation.screenshotTick, 1500u);
    ASSERT_TRUE(appDesc.automation.shadow.quality.has_value());
    EXPECT_EQ(*appDesc.automation.shadow.quality, EShadowQuality::High);
    ASSERT_TRUE(appDesc.automation.shadow.directionalEnabled.has_value());
    EXPECT_TRUE(*appDesc.automation.shadow.directionalEnabled);
}

TEST_F(AppAutomationConfigTest, LoadConfigReadsSmokeRenderResolutionAndPipelineSwitch)
{
    writeAutomationConfig(DEFAULT_AUTOMATION_CONFIG_PATH,
                          R"({
  "smoke": {
    "log": { "level": "warn", "detailLevel": "error" },
    "renderResolution": { "width": 1600, "height": 900, "frame": 4 },
    "renderPipeline": { "target": "forward", "frame": 7 }
  }
})");

    AppDesc appDesc;

    AppAutomation::loadConfig(appDesc);
    AppAutomation::applyStartupOverrides(appDesc);

    ASSERT_TRUE(appDesc.automation.logLevel.has_value());
    EXPECT_EQ(*appDesc.automation.logLevel, logcc::LogLevel::Warn);
    ASSERT_TRUE(appDesc.automation.logDetailLevel.has_value());
    EXPECT_EQ(*appDesc.automation.logDetailLevel, logcc::LogLevel::Error);

    ASSERT_TRUE(appDesc.automation.renderResolution.has_value());
    EXPECT_EQ(appDesc.automation.renderResolution->width, 1600u);
    EXPECT_EQ(appDesc.automation.renderResolution->height, 900u);
    EXPECT_EQ(appDesc.automation.renderResolution->hostTick, 4u);

    ASSERT_TRUE(appDesc.automation.pipelineSwitch.has_value());
    EXPECT_EQ(appDesc.automation.pipelineSwitch->target, EAutomationRenderPipeline::Forward);
    EXPECT_EQ(appDesc.automation.pipelineSwitch->hostTick, 7u);
}

TEST_F(AppAutomationConfigTest, LoadConfigReadsShadowResolutionAutomationOverride)
{
    writeAutomationConfig(DEFAULT_AUTOMATION_CONFIG_PATH,
                          R"({
  "shadow": {
    "quality": "high",
    "directionalEnabled": false,
    "resolution": 3072
  }
})");

    AppDesc appDesc;

    AppAutomation::loadConfig(appDesc);
    AppAutomation::applyStartupOverrides(appDesc);

    ASSERT_TRUE(appDesc.automation.shadow.quality.has_value());
    EXPECT_EQ(*appDesc.automation.shadow.quality, EShadowQuality::High);
    ASSERT_TRUE(appDesc.automation.shadow.directionalEnabled.has_value());
    EXPECT_FALSE(*appDesc.automation.shadow.directionalEnabled);
    ASSERT_TRUE(appDesc.automation.shadow.resolution.has_value());
    EXPECT_EQ(*appDesc.automation.shadow.resolution, 3072u);
}

TEST_F(AppAutomationConfigTest, LoadConfigReadsDeferredSsaoAndPostprocessAutomationOverrides)
{
    writeAutomationConfig(DEFAULT_AUTOMATION_CONFIG_PATH,
                          R"({
  "smoke": {
    "deferred": {
      "ssao": { "enabled": false }
    },
    "postprocess": {
      "enabled": true,
      "bloom": { "enabled": true },
      "toneMapping": { "enabled": true, "curve": "uncharted2" }
    }
  }
})");

    AppDesc appDesc;

    AppAutomation::loadConfig(appDesc);
    AppAutomation::applyStartupOverrides(appDesc);

    ASSERT_TRUE(appDesc.automation.deferred.ssaoEnabled.has_value());
    EXPECT_FALSE(*appDesc.automation.deferred.ssaoEnabled);

    ASSERT_TRUE(appDesc.automation.postprocess.enabled.has_value());
    EXPECT_TRUE(*appDesc.automation.postprocess.enabled);

    ASSERT_TRUE(appDesc.automation.postprocess.bloomEnabled.has_value());
    EXPECT_TRUE(*appDesc.automation.postprocess.bloomEnabled);

    ASSERT_TRUE(appDesc.automation.postprocess.toneMappingEnabled.has_value());
    EXPECT_TRUE(*appDesc.automation.postprocess.toneMappingEnabled);

    ASSERT_TRUE(appDesc.automation.postprocess.toneMappingCurve.has_value());
    EXPECT_EQ(*appDesc.automation.postprocess.toneMappingCurve, PostProcessingState::EToneMappingCurve::Uncharted2);
}


TEST_F(AppAutomationConfigTest, NoFocusDefaultsForScriptedRunsAndFocusOverride)
{
    AppDesc plain;
    initDesc(plain, {"ya-test"});
    EXPECT_FALSE(plain.automation.bNoFocus);

    AppDesc noFocus;
    initDesc(noFocus, {"ya-test", "--no-focus"});
    EXPECT_TRUE(noFocus.automation.bNoFocus);

    AppDesc screenshot;
    initDesc(screenshot, {"ya-test", "--screenshot=/tmp/no-focus-test.png"});
    EXPECT_TRUE(screenshot.automation.bNoFocus);

    AppDesc automation;
    initDesc(automation, {"ya-test", "--automation-config=/tmp/no-focus-test.json"});
    EXPECT_TRUE(automation.automation.bNoFocus);

    AppDesc focus;
    initDesc(focus, {"ya-test", "--no-focus", "--focus"});
    EXPECT_FALSE(focus.automation.bNoFocus);

    AppDesc focusScreenshot;
    initDesc(focusScreenshot, {"ya-test", "--screenshot=/tmp/no-focus-test.png", "--focus"});
    EXPECT_FALSE(focusScreenshot.automation.bNoFocus);
}

TEST_F(AppAutomationConfigTest, ResourceResolveDerivedResourceGcDelayConstantIsStable)
{
    EXPECT_EQ(EnvironmentLightingProcessor::DERIVED_RESOURCE_GC_DELAY_TICKS, 300u);
}

} // namespace
} // namespace ya

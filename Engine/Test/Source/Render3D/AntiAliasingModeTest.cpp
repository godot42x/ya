#include "Render3D/Common/AntiAliasingMode.h"
#include "Render3D/Common/RenderPipelineSettings.h"

#include "Core/Config/ConfigManager.h"
#include "Core/System/VirtualFileSystem.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>

namespace ya
{

namespace
{

constexpr const char* kLegacyFxaaKey = "render.postprocess.fxaa.enabled";
constexpr const char* kLegacyTaaKey  = "render.deferred.taa.enabled";
/// The spelling the first TAA version persisted under (a flat settings key).
constexpr const char* kLegacyTaaCamelKey = "render.deferred.taaEnabled";

} // namespace

TEST(AntiAliasingModeTest, NamesRoundTripThroughText)
{
    EXPECT_STREQ(toString(EAntiAliasing::Off), "off");
    EXPECT_STREQ(toString(EAntiAliasing::FXAA), "fxaa");
    EXPECT_STREQ(toString(EAntiAliasing::TAA), "taa");

    for (const EAntiAliasing mode : {EAntiAliasing::Off, EAntiAliasing::FXAA, EAntiAliasing::TAA})
    {
        EAntiAliasing parsed = EAntiAliasing::Off;
        ASSERT_TRUE(tryParseAntiAliasing(toString(mode), parsed)) << toString(mode);
        EXPECT_EQ(parsed, mode);
    }
    // The config file is hand-editable, so the casing is not the user's problem.
    EAntiAliasing mixed = EAntiAliasing::Off;
    ASSERT_TRUE(tryParseAntiAliasing("TAA", mixed));
    EXPECT_EQ(mixed, EAntiAliasing::TAA);
}

TEST(AntiAliasingModeTest, UnknownTextIsRefusedRatherThanGuessed)
{
    EAntiAliasing parsed = EAntiAliasing::FXAA;
    EXPECT_FALSE(tryParseAntiAliasing("fxaa2", parsed));
    EXPECT_FALSE(tryParseAntiAliasing("", parsed));
    EXPECT_FALSE(tryParseAntiAliasing("fx", parsed));
    // A refused parse leaves the caller's value alone: refusing is not a mode.
    EXPECT_EQ(parsed, EAntiAliasing::FXAA);
}

class AntiAliasingConfigTest : public ::testing::Test
{
  protected:
    std::filesystem::path _originalCwd;
    std::filesystem::path _tempRoot;

    void SetUp() override
    {
        _originalCwd = std::filesystem::current_path();
        _tempRoot    = std::filesystem::temp_directory_path() /
                    std::filesystem::path("ya-aa-mode-test-" +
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

    void setNewKey(const char* value)
    {
        ConfigManager::get().set("runtime", std::string(aa_settings::kRuntimeConfigKey), std::string(value));
    }
};

TEST_F(AntiAliasingConfigTest, NewModeKeyWinsOverTheLegacySwitches)
{
    ConfigManager::get().set("runtime", kLegacyFxaaKey, true);
    ConfigManager::get().set("runtime", kLegacyTaaKey, true);
    setNewKey("off");

    // Both legacy switches say on; the explicit mode says off. The mode is the
    // truth, so nothing has to be normalized or guessed.
    EXPECT_EQ(aa_settings::loadRuntimeSetting(EAntiAliasing::TAA), EAntiAliasing::Off);
}

TEST_F(AntiAliasingConfigTest, LegacyFxaaMapsToTheMode)
{
    ConfigManager::get().set("runtime", kLegacyFxaaKey, true);
    EXPECT_EQ(aa_settings::loadRuntimeSetting(EAntiAliasing::Off), EAntiAliasing::FXAA);
}

TEST_F(AntiAliasingConfigTest, LegacyTaaMapsToTheMode)
{
    ConfigManager::get().set("runtime", kLegacyTaaKey, true);
    EXPECT_EQ(aa_settings::loadRuntimeSetting(EAntiAliasing::Off), EAntiAliasing::TAA);
}

TEST_F(AntiAliasingConfigTest, TheFirstTaaSpellingAlsoMapsToTheMode)
{
    // R-01 shipped its own switch under a flat key; a file written by that
    // version still names TAA, and it has to keep meaning TAA.
    ConfigManager::get().set("runtime", kLegacyTaaCamelKey, true);
    EXPECT_EQ(aa_settings::loadRuntimeSetting(EAntiAliasing::Off), EAntiAliasing::TAA);
}

/// The state the old two-switch config could reach and the engine could not
/// honor: both on. One mode comes out, and it is TAA -- the stronger claim, and
/// the one whose resolve the FXAA pass would only blur.
TEST_F(AntiAliasingConfigTest, BothLegacySwitchesNormalizeToOneMode)
{
    ConfigManager::get().set("runtime", kLegacyFxaaKey, true);
    ConfigManager::get().set("runtime", kLegacyTaaKey, true);

    const EAntiAliasing mode = aa_settings::loadRuntimeSetting(EAntiAliasing::Off);
    EXPECT_EQ(mode, EAntiAliasing::TAA);
    // Idempotent: asking again does not accumulate or flip.
    EXPECT_EQ(aa_settings::loadRuntimeSetting(EAntiAliasing::Off), EAntiAliasing::TAA);
}

TEST_F(AntiAliasingConfigTest, NoKeyAtAllKeepsTheBaseline)
{
    EXPECT_EQ(aa_settings::loadRuntimeSetting(EAntiAliasing::Off), EAntiAliasing::Off);
    EXPECT_EQ(aa_settings::loadRuntimeSetting(EAntiAliasing::FXAA), EAntiAliasing::FXAA);
}

TEST_F(AntiAliasingConfigTest, UnknownValueRunsOffInsteadOfGuessing)
{
    setNewKey("smaa");
    EXPECT_EQ(aa_settings::loadRuntimeSetting(EAntiAliasing::TAA), EAntiAliasing::Off);
}

TEST_F(AntiAliasingConfigTest, SavingWritesOnlyTheNewKey)
{
    aa_settings::saveRuntimeSetting(EAntiAliasing::FXAA);

    auto& config = ConfigManager::get();
    std::string stored;
    ASSERT_TRUE(config.tryGet<std::string>("runtime", std::string(aa_settings::kRuntimeConfigKey), stored));
    EXPECT_EQ(stored, "fxaa");
    // The legacy switches are not written back: a downgrade must not resurrect
    // the two-switch state this change removed.
    EXPECT_FALSE(config.hasValue("runtime", kLegacyFxaaKey));
    EXPECT_FALSE(config.hasValue("runtime", kLegacyTaaKey));

    EXPECT_EQ(aa_settings::loadRuntimeSetting(EAntiAliasing::Off), EAntiAliasing::FXAA);
}

} // namespace ya

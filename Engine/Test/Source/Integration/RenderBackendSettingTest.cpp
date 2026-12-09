#include "GameRuntime/Settings/RenderBackendSetting.h"

#include "Core/Config/ConfigManager.h"
#include "Core/System/VirtualFileSystem.h"
#include "RHI/Render.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace ya
{
namespace
{

constexpr const char* RUNTIME_CONFIG_PATH = "Engine/Saved/Config/Runtime.json";

/// The backend a launch will use is recorded in ONE place (the runtime document, under
/// `render.apiRequested`) and read back from that same place. These cases pin the three facts a
/// restart-to-switch design depends on:
///   - a recorded backend survives a write + flush and reads back as the same backend;
///   - recording does NOT touch the running backend (a restart is the switch, a selection is not);
///   - a value this build cannot compile is refused at record time, not inherited as a silent
///     no-op at the next start.
class RenderBackendSettingTest : public ::testing::Test
{
  protected:
    std::filesystem::path _originalCwd;
    std::filesystem::path _tempRoot;

    void SetUp() override
    {
        _originalCwd = std::filesystem::current_path();
        _tempRoot    = std::filesystem::temp_directory_path() /
                    std::filesystem::path(
                        "ya-render-backend-setting-test-" +
                        std::to_string(::testing::UnitTest::GetInstance()->current_test_info()->line()));

        std::filesystem::remove_all(_tempRoot);
        std::filesystem::create_directories(_tempRoot);
        std::filesystem::current_path(_tempRoot);

        VirtualFileSystem::init();
        ConfigManager::get().init();
        ConfigManager::get().openDocument(render_backend_setting::kConfigDocument, RUNTIME_CONFIG_PATH);
    }

    void TearDown() override
    {
        ConfigManager::get().shutdown();
        std::filesystem::current_path(_originalCwd);
        std::filesystem::remove_all(_tempRoot);
    }
};

/// Nothing recorded reads as None: the next start then takes --render-api or the build default,
/// and this module must not invent a value for a document that says nothing.
TEST_F(RenderBackendSettingTest, NothingRecordedReadsAsNone)
{
    EXPECT_EQ(render_backend_setting::stored(), ERenderAPI::None);
}

/// The whole point of a single source: what `record` writes, `stored` reads back, as the same
/// backend -- and it is on disk, so a restart sees it.
TEST_F(RenderBackendSettingTest, RecordingSurvivesFlushAndReadsBack)
{
    if (!IRender::isRenderAPIAvailable(ERenderAPI::OpenGL)) {
        GTEST_SKIP() << "this build compiles no OpenGL backend";
    }

    ASSERT_TRUE(render_backend_setting::record(ERenderAPI::OpenGL));
    EXPECT_EQ(render_backend_setting::stored(), ERenderAPI::OpenGL);

    // Read back from the FILE, not the in-memory document: a value that did not reach disk is what
    // a restart loses, which is exactly the failure this design cannot tolerate.
    std::ifstream stream(RUNTIME_CONFIG_PATH);
    ASSERT_TRUE(stream.is_open());
    const std::string body((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    EXPECT_NE(body.find("apiRequested"), std::string::npos) << "the key is not in the file";
    EXPECT_NE(body.find("opengl"), std::string::npos) << "the chosen backend is not in the file";
}

/// A backend this build does not carry is refused when it is chosen. If it were written, the next
/// start would fail where nobody is looking, and the selection would look like it silently did
/// nothing -- the failure belongs at the record, where the user still is.
TEST_F(RenderBackendSettingTest, AnUncompiledBackendIsNotRecorded)
{
    const ERenderAPI::T absent = IRender::isRenderAPIAvailable(ERenderAPI::Vulkan) ? ERenderAPI::Metal
                                                                                  : ERenderAPI::Vulkan;
    if (IRender::isRenderAPIAvailable(absent)) {
        GTEST_SKIP() << "this build happens to compile the supposedly-absent backend";
    }

    EXPECT_FALSE(render_backend_setting::record(absent));
    EXPECT_EQ(render_backend_setting::stored(), ERenderAPI::None) << "a refused record must not write";
}

/// A backend with no stored spelling cannot be recorded: writing a guess is how the file starts
/// naming something the reader does not understand.
TEST_F(RenderBackendSettingTest, ABackendWithNoStoredSpellingIsNotRecorded)
{
    EXPECT_FALSE(render_backend_setting::record(ERenderAPI::None));
    EXPECT_EQ(render_backend_setting::stored(), ERenderAPI::None);
}

/// The pair that proves this is not an in-place switch: recording a DIFFERENT backend leaves the
/// value that would be running alone. `record` has no path that touches `IRender`, and the test
/// says so by construction -- there is no device in this fixture at all.
TEST_F(RenderBackendSettingTest, RecordingDoesNotCreateOrTouchADevice)
{
    if (!IRender::isRenderAPIAvailable(ERenderAPI::OpenGL)) {
        GTEST_SKIP() << "this build compiles no OpenGL backend";
    }
    // No window, no device: if `record` reached for the renderer this would fail to build or abort.
    ASSERT_TRUE(render_backend_setting::record(ERenderAPI::OpenGL));
    EXPECT_EQ(render_backend_setting::stored(), ERenderAPI::OpenGL);
}

} // namespace
} // namespace ya

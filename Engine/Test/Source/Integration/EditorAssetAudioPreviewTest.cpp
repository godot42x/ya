#include "GameEditor/EditorLayer.h"

#include "Audio/AudioSystem.h"
#include "Core/System/VirtualFileSystem.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>

namespace ya
{

// The Asset Inspector owns no playback state: EditorLayer owns the preview
// voice, and these cases pin the lifecycle the tab and the editor rely on. A
// headless process has no output device, so a play request is recorded as a
// state instead of produced sound -- which is exactly the contract the plan
// asks for ("headless only proves no-op / no crash").
namespace
{

[[nodiscard]] bool isHeadlessNoDevice()
{
    return !AudioSystem::get().isAvailable();
}

/// A real .ogg the audio backend can decode, found by walking up from the
/// test working directory. Empty when the checkout audio is not reachable, in
/// which case the device-gated real-play case skips instead of faking playback.
[[nodiscard]] std::string findExampleOgg()
{
    std::error_code       ec;
    std::filesystem::path directory = std::filesystem::current_path(ec);
    if (ec) {
        return {};
    }
    for (int depth = 0; depth < 8 && !directory.empty(); ++depth) {
        const std::filesystem::path candidate =
            directory / "Example/2DRpgPrototype/Content/Audio/UI/click.ogg";
        if (std::filesystem::exists(candidate, ec)) {
            return candidate.string();
        }
        if (!directory.has_parent_path() || directory.parent_path() == directory) {
            break;
        }
        directory = directory.parent_path();
    }
    return {};
}

} // namespace

TEST(EditorAssetAudioPreview, NothingPlaysBeforeAnyRequestAndStopIsSafe)
{
    EditorLayer layer(nullptr);

    EXPECT_EQ(layer.audioPreviewState(), EAudioPreviewState::Idle);
    EXPECT_FALSE(layer.isAudioPreviewPlaying());
    EXPECT_TRUE(layer.audioPreviewPath().empty());
    EXPECT_TRUE(layer.inspectedAssetPath().empty());

    // Stopping with no voice, and detaching with no App, must both be no-ops.
    layer.stopAudioPreview();
    EXPECT_EQ(layer.audioPreviewState(), EAudioPreviewState::Idle);
    layer.onDetach();
    EXPECT_EQ(layer.audioPreviewState(), EAudioPreviewState::Idle);
}

TEST(EditorAssetAudioPreview, InspectingAnAssetNeverStartsAnAudition)
{
    EditorLayer layer(nullptr);
    layer.inspectAsset("Content:Audio/click.ogg");

    EXPECT_EQ(layer.inspectedAssetPath(), "Content:Audio/click.ogg");
    // Selecting is not playing: the Play button is the only trigger.
    EXPECT_EQ(layer.audioPreviewState(), EAudioPreviewState::Idle);
    EXPECT_FALSE(layer.isAudioPreviewPlaying());
    EXPECT_TRUE(layer.audioPreviewPath().empty());
}

TEST(EditorAssetAudioPreview, MissingAssetPlaysNoVoiceAndRecordsWhy)
{
    EditorLayer layer(nullptr);
    layer.inspectAsset("Content:Audio/__missing__.ogg");
    layer.playAudioPreview("Content:Audio/__missing__.ogg");

    EXPECT_FALSE(layer.isAudioPreviewPlaying());
    EXPECT_TRUE(layer.audioPreviewPath().empty());
    const EAudioPreviewState state = layer.audioPreviewState();
    if (isHeadlessNoDevice()) {
        EXPECT_EQ(state, EAudioPreviewState::NoDevice);
    }
    else {
        EXPECT_EQ(state, EAudioPreviewState::Failed);
    }

    // Empty path is refused before any device question.
    layer.stopAudioPreview();
    layer.playAudioPreview("");
    EXPECT_EQ(layer.audioPreviewState(), EAudioPreviewState::Idle);
}

TEST(EditorAssetAudioPreview, SwitchingAssetDropsTheOldPreviewState)
{
    EditorLayer layer(nullptr);
    layer.inspectAsset("Content:Audio/click.ogg");
    layer.playAudioPreview("Content:Audio/click.ogg");
    // Headless (or a missing clip) never starts a voice; the state still records
    // why, which is what the switch below must clear.
    ASSERT_FALSE(layer.isAudioPreviewPlaying());

    // Re-selecting the same asset is not a switch, so the recorded state stays.
    const EAudioPreviewState recorded = layer.audioPreviewState();
    layer.inspectAsset("Content:Audio/click.ogg");
    EXPECT_EQ(layer.audioPreviewState(), recorded);

    // A different asset is a switch: the old preview is dropped.
    layer.inspectAsset("Content:Audio/hit.ogg");
    EXPECT_EQ(layer.audioPreviewState(), EAudioPreviewState::Idle);
    EXPECT_TRUE(layer.audioPreviewPath().empty());
    EXPECT_FALSE(layer.isAudioPreviewPlaying());
}

TEST(EditorAssetAudioPreview, StopReturnsToIdleFromARecordedFailure)
{
    EditorLayer layer(nullptr);
    layer.playAudioPreview("Content:Audio/__missing__.ogg");
    ASSERT_FALSE(layer.isAudioPreviewPlaying());

    layer.stopAudioPreview();
    EXPECT_EQ(layer.audioPreviewState(), EAudioPreviewState::Idle);
    EXPECT_FALSE(layer.isAudioPreviewPlaying());
    EXPECT_TRUE(layer.audioPreviewPath().empty());
}

// Last in the suite on purpose: it is the only case that opens the device, so
// it must not flip the audio system out of its headless state for the cases
// above. A headless host (CI) skips rather than pretending a voice played.
TEST(EditorAssetAudioPreview, PlayStartsAVoiceAndStopReleasesIt)
{
    if (!AudioSystem::get().init()) {
        GTEST_SKIP() << "no audio device; a real voice cannot be started";
    }
    const std::string ogg = findExampleOgg();
    if (ogg.empty()) {
        GTEST_SKIP() << "no .ogg asset reachable from the test working directory";
    }
    if (VirtualFileSystem::get() == nullptr) {
        VirtualFileSystem::init();
    }

    EditorLayer layer(nullptr);
    layer.inspectAsset(ogg);
    layer.playAudioPreview(ogg);

    ASSERT_TRUE(layer.isAudioPreviewPlaying());
    EXPECT_EQ(layer.audioPreviewState(), EAudioPreviewState::Playing);
    EXPECT_EQ(layer.audioPreviewPath(), ogg);
    // The clip is in the audio system catalog: loadClip really decoded it.
    EXPECT_NE(AudioSystem::get().findClip(ogg), nullptr);

    layer.stopAudioPreview();
    EXPECT_EQ(layer.audioPreviewState(), EAudioPreviewState::Idle);
    EXPECT_FALSE(layer.isAudioPreviewPlaying());
    EXPECT_TRUE(layer.audioPreviewPath().empty());

    // Let the backend reclaim the stopped voice; the process must stay intact.
    AudioSystem::get().update(0.016f);

    // Leave the process as it found it: every other suite runs headless.
    AudioSystem::get().shutdown();
}

} // namespace ya

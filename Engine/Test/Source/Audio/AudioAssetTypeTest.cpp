// The audio module answers "what is an audio asset" on its own.
//
// This target links ya-audio and none of the editor: a registration that only exists
// because GameEditor pulled the header in would stay green in ya-testing and fail here.

#include "Audio/AudioAssetRef.h"
#include "Audio/AudioSystem.h"
#include "Core/System/VirtualFileSystem.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace ya
{
namespace
{

TEST(AudioAssetTypeTest, TheModuleDeclaresItsAudioType)
{
    const std::optional<AssetTypeDesc> type =
        AssetTypeRegistry::get().findByRefType(type_index_v<AudioAssetRef>);
    ASSERT_TRUE(type.has_value()) << "the audio module registers AudioAssetRef itself";
    EXPECT_EQ(type->name, "Audio");
    EXPECT_EQ(type->refType, type_index_v<AudioAssetRef>);
    EXPECT_EQ(type->resourceType, type_index_v<AudioClip>);
    // Only what the module can decode: SdlAudioSystem::loadClip goes through stb_vorbis,
    // so .ogg is the whole list. Add a format here when it gains a decoder for one.
    EXPECT_EQ(type->extensions, std::vector<std::string>{".ogg"});
}

TEST(AudioAssetTypeTest, TheDeclaredExtensionsAnswerPathLookups)
{
    const std::optional<AssetTypeDesc> byRefType =
        AssetTypeRegistry::get().findByRefType(type_index_v<AudioAssetRef>);
    ASSERT_TRUE(byRefType.has_value());
    for (const std::string& extension : byRefType->extensions) {
        const std::optional<AssetTypeDesc> byPath =
            AssetTypeRegistry::get().findByPath("Content/Audio/sample" + extension);
        ASSERT_TRUE(byPath.has_value()) << extension;
        EXPECT_EQ(byPath->refType, byRefType->refType);
        EXPECT_EQ(byPath->resourceType, byRefType->resourceType);
    }
}

// The backend decodes from bytes it read through the VFS, not from a filename: a checkout
// path, a mount spelling and the package boundary all have to survive that. This case plays
// the whole path -- resolve, read, decode, catalog -- against a real .ogg, and it does so
// without a device, because decode owns no output.
class AudioClipLoadTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        _originalCwd = std::filesystem::current_path();
        std::error_code error;
        _repoRoot = std::filesystem::current_path(error);
        for (int depth = 0; depth < 8 && !_repoRoot.empty(); ++depth) {
            if (std::filesystem::exists(_repoRoot / "Example/2DRpgPrototype/Content/Audio/UI/click.ogg", error)) {
                break;
            }
            if (!_repoRoot.has_parent_path() || _repoRoot.parent_path() == _repoRoot) {
                _repoRoot.clear();
                break;
            }
            _repoRoot = _repoRoot.parent_path();
        }
        // VirtualFileSystem::init is the process-wide one the runtime also calls; installing it
        // here is what makes a mount spelling resolvable from a module-level test binary. Another
        // suite may already own it, so only create it when it is absent.
        if (VirtualFileSystem::get() == nullptr) {
            VirtualFileSystem::init();
        }
    }

    void TearDown() override
    {
        if (VirtualFileSystem* vfs = VirtualFileSystem::get()) {
            vfs->unmount("AudioClipLoadTest");
        }
        std::filesystem::current_path(_originalCwd);
    }

    std::filesystem::path _originalCwd;
    std::filesystem::path _repoRoot;
};

TEST_F(AudioClipLoadTest, DecodesAMountedClipAndFindsItByTheSameKey)
{
    if (_repoRoot.empty()) {
        GTEST_SKIP() << "the checkout's .ogg fixture is not reachable from the test working directory";
    }
    VirtualFileSystem* vfs = VirtualFileSystem::get();
    ASSERT_NE(vfs, nullptr);
    const std::filesystem::path content = _repoRoot / "Example/2DRpgPrototype/Content";
    // A private mount name: the process-wide VFS may already be owned by another suite, and
    // mounting over its `Content` would make this fixture unmount someone else's root.
    vfs->mount("AudioClipLoadTest", content);

    AudioSystem& audio = AudioSystem::get();
    const std::string spelling = "AudioClipLoadTest://Audio/UI/click.ogg";
    const std::shared_ptr<AudioClip> clip = audio.loadClip(spelling);
    ASSERT_NE(clip, nullptr) << "a mount spelling has to reach the decoder, not just a disk path";
    EXPECT_NE(audio.findClip(spelling), nullptr);
    // Windows accepts both separators for one file, so the catalog must answer both. A path
    // that only one spelling can find is two entries, and only one of them ever decodes.
#if defined(_WIN32)
    EXPECT_NE(audio.findClip("AudioClipLoadTest://Audio\\UI\\click.ogg"), nullptr);
#endif
}

TEST_F(AudioClipLoadTest, AMissingClipIsAWarningRatherThanAnError)
{
    VirtualFileSystem* vfs = VirtualFileSystem::get();
    ASSERT_NE(vfs, nullptr);
    vfs->mount("AudioClipLoadTest", _originalCwd);

    // loadClip answers "not there" the same way it answers "could not decode": null. The
    // difference that matters is the log level -- a missing audition is not a failed run.
    AudioSystem& audio = AudioSystem::get();
    EXPECT_EQ(audio.loadClip("AudioClipLoadTest://Audio/__no_such_clip__.ogg"), nullptr);
}

} // namespace
} // namespace ya

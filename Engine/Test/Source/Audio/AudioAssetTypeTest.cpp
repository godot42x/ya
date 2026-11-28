// The audio module answers "what is an audio asset" on its own.
//
// This target links ya-audio and none of the editor: a registration that only exists
// because GameEditor pulled the header in would stay green in ya-testing and fail here.

#include "Audio/AudioAssetRef.h"

#include <gtest/gtest.h>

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

} // namespace
} // namespace ya

// The Lua module answers "what is a script asset" on its own.
//
// This target links ya-script-lua and none of the editor: a registration that only
// exists because GameEditor pulled the header in would stay green in ya-testing and
// fail here.

#include "Script/Lua/LuaScriptAssetRef.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

namespace ya
{
namespace
{

TEST(LuaScriptAssetTypeTest, TheModuleDeclaresItsScriptType)
{
    const std::optional<AssetTypeDesc> type =
        AssetTypeRegistry::get().findByRefType(type_index_v<LuaScriptAssetRef>);
    ASSERT_TRUE(type.has_value()) << "the Lua module registers LuaScriptAssetRef itself";
    EXPECT_EQ(type->name, "LuaScript");
    EXPECT_EQ(type->refType, type_index_v<LuaScriptAssetRef>);
    EXPECT_EQ(type->extensions, std::vector<std::string>{".lua"});
    // A script is source text the backend reads by path: no resource slot, so no
    // resource type. Sidecar identity for scripts is separate work; the editor
    // only needs this row to know a path is a script.
    EXPECT_EQ(type->resourceType, type_index_t{0});
    EXPECT_FALSE(type->isDocument);
}

TEST(LuaScriptAssetTypeTest, TheDeclaredExtensionAnswersPathLookups)
{
    const std::optional<AssetTypeDesc> byPath = AssetTypeRegistry::get().findByPath("Content/UI/panel.lua");
    ASSERT_TRUE(byPath.has_value());
    EXPECT_EQ(byPath->refType, type_index_v<LuaScriptAssetRef>);
    EXPECT_EQ(byPath->name, "LuaScript");
    EXPECT_EQ(byPath->extensions, std::vector<std::string>{".lua"});
}

} // namespace
} // namespace ya

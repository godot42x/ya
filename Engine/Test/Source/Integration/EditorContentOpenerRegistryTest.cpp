#include "GameEditor/UI/Shell/EditorContentOpenerRegistry.h"

#include "Core/Common/AssetTypeRegistry.h"
#include "Core/Common/SpriteAnimationSet.h"
#include "GUI/Widgets/UIDocumentAssetRef.h"
#include "GameRuntime/Sequence/SequenceAssetRef.h"
#include "Resource/Core/Material/MaterialDocument.h"
#include "Scene/Serialization/PrefabDocument.h"
#include "Scene/Serialization/SceneAssetRef.h"
#include "Script/Lua/LuaScriptAssetRef.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

namespace ya
{
namespace
{

void openA(EditorLayer&, std::string) {}
void openB(EditorLayer&, std::string) {}

using OpenerFn = void (*)(EditorLayer&, std::string);

[[nodiscard]] const OpenerFn* storedFn(const EditorContentOpener* opener)
{
    return opener != nullptr ? opener->target<OpenerFn>() : nullptr;
}

[[nodiscard]] bool hasType(const EditorContentOpenerRegistry& registry, type_index_t refType)
{
    for (const FEditorContentOpener& entry : registry.all()) {
        if (entry.refType == refType) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST(EditorContentOpenerRegistryTest, RegisteredTypeMatchesOnlyItsDeclaredExtensions)
{
    EditorContentOpenerRegistry registry;
    registry.registerOpener(type_index_v<LuaScriptAssetRef>, &openA);

    const OpenerFn* script = storedFn(registry.openerForPath("Content/UI/panel.lua"));
    ASSERT_NE(script, nullptr);
    EXPECT_EQ(*script, &openA);

    // The path -> type step belongs to AssetTypeRegistry, which compares the
    // declared spelling; a name that is not a script is not a script.
    EXPECT_EQ(registry.openerForPath("Content/UI/panel.txt"), nullptr);
    EXPECT_EQ(registry.openerForPath("Content/UI/panel.luau"), nullptr);
    EXPECT_EQ(registry.openerForPath(""), nullptr);
}

TEST(EditorContentOpenerRegistryTest, UnregisteredTypeHasNoOpener)
{
    EditorContentOpenerRegistry registry;
    EXPECT_TRUE(registry.all().empty());
    EXPECT_EQ(registry.openerForPath("Content/UI/panel.lua"), nullptr);

    // Registering an opener for one type does not make other types openable.
    registry.registerOpener(type_index_v<LuaScriptAssetRef>, &openA);
    EXPECT_EQ(registry.openerForPath("Content/Scenes/Town.scene.json"), nullptr);
}

TEST(EditorContentOpenerRegistryTest, LaterRegistrationReplacesAndAppends)
{
    EditorContentOpenerRegistry registry;
    registry.registerOpener(type_index_v<LuaScriptAssetRef>, &openA);
    registry.registerOpener(type_index_v<LuaScriptAssetRef>, &openB);
    registry.registerOpener(type_index_v<LuaScriptAssetRef>, EditorContentOpener{});
    EXPECT_EQ(registry.all().size(), 1u);
    const OpenerFn* script = storedFn(registry.openerForPath("Hero.lua"));
    ASSERT_NE(script, nullptr);
    EXPECT_EQ(*script, &openB);

    registry.registerOpener(type_index_v<SceneAssetRef>, &openA);
    EXPECT_EQ(registry.all().size(), 2u);
    EXPECT_EQ(*storedFn(registry.openerForPath("Hero.lua")), &openB);
    EXPECT_EQ(*storedFn(registry.openerForPath("Town.scene.json")), &openA);
}

TEST(EditorContentOpenerRegistryTest, BuiltinOpenersCoverEveryOpenableAssetType)
{
    EditorContentOpenerRegistry registry;
    registerBuiltinContentOpeners(registry);

    EXPECT_EQ(registry.all().size(), 7u);
    for (const FEditorContentOpener& entry : registry.all()) {
        const std::optional<AssetTypeDesc> type = AssetTypeRegistry::get().findByRefType(entry.refType);
        ASSERT_TRUE(type.has_value()) << "an opener must key a registered asset type";
        EXPECT_FALSE(type->extensions.empty()) << type->name;
    }

    EXPECT_TRUE(hasType(registry, type_index_v<SceneAssetRef>));
    EXPECT_TRUE(hasType(registry, type_index_v<PrefabAssetRef>));
    EXPECT_TRUE(hasType(registry, type_index_v<LuaScriptAssetRef>));
    EXPECT_TRUE(hasType(registry, type_index_v<UIDocumentAssetRef>));
    EXPECT_TRUE(hasType(registry, type_index_v<MaterialAssetRef>));
    EXPECT_TRUE(hasType(registry, type_index_v<SpriteAnimationSetRef>));
    EXPECT_TRUE(hasType(registry, type_index_v<SequenceAssetRef>));

    EXPECT_NE(registry.openerForPath("Content/Town.scene.json"), nullptr);
    EXPECT_NE(registry.openerForPath("Content/Pair.prefab.json"), nullptr);
    EXPECT_NE(registry.openerForPath("Content/Hero.lua"), nullptr);
    EXPECT_NE(registry.openerForPath("Content/Panel.yaui.json"), nullptr);
    EXPECT_NE(registry.openerForPath("Content/Lit.ya.material.json"), nullptr);
    EXPECT_NE(registry.openerForPath("Content/Hero.yaanim.json"), nullptr);
    EXPECT_NE(registry.openerForPath("Content/Sequences/csm_slow.sequence.json"), nullptr);
    EXPECT_EQ(registry.openerForPath("Content/notes.json"), nullptr);

    registerBuiltinContentOpeners(registry);
    EXPECT_EQ(registry.all().size(), 7u);
}

TEST(EditorContentOpenerRegistryTest, DeadMaterialSpellingsAreNotOpeners)
{
    EditorContentOpenerRegistry registry;
    registerBuiltinContentOpeners(registry);

    // ".mat"/".material" were never the material document's extension and no file
    // in the tree carries them; the material type answers with .ya.material.json.
    EXPECT_EQ(registry.openerForPath("Content/Lit.mat"), nullptr);
    EXPECT_EQ(registry.openerForPath("Content/Lit.material"), nullptr);
    EXPECT_NE(registry.openerForPath("Content/Lit.ya.material.json"), nullptr);
}

TEST(EditorContentOpenerRegistryTest, AudioHasNoDocumentOpener)
{
    EditorContentOpenerRegistry registry;
    registerBuiltinContentOpeners(registry);

    // Auditioning is the Asset Inspector's explicit Play button, driven by the
    // selection, not by a document editor. A double click on an .ogg must find
    // no opener rather than pretend one exists.
    EXPECT_EQ(registry.openerForPath("Content/Audio/click.ogg"), nullptr);
}

TEST(EditorContentOpenerRegistryTest, ProcessRegistryIncludesBuiltinOpeners)
{
    const EditorContentOpenerRegistry& registry = EditorContentOpenerRegistry::get();
    EXPECT_NE(registry.openerForPath("Content/Town.scene.json"), nullptr);
    EXPECT_NE(registry.openerForPath("Content/Hero.lua"), nullptr);
    EXPECT_NE(registry.openerForPath("Content/Panel.yaui.json"), nullptr);
    EXPECT_NE(registry.openerForPath("Content/Lit.ya.material.json"), nullptr);
    EXPECT_NE(registry.openerForPath("Content/Hero.yaanim.json"), nullptr);
    EXPECT_EQ(&EditorContentOpenerRegistry::get(), &registry);
}

} // namespace ya

#include "GameEditor/UI/Shell/EditorContentOpenerRegistry.h"

#include "Core/Common/AssetTypeRegistry.h"
#include "Core/System/VirtualFileSystem.h"
#include "GameEditor/Animation/SpriteAnimationSetEditModel.h"
#include "GameEditor/EditorLayer.h"
#include "GameEditor/UI/Ops/EditorPrefabOps.h"
#include "GameRuntime/Sequence/SequenceAssetRef.h"
#include "GUI/Widgets/UIDocumentAssetRef.h"
#include "Resource/Core/Material/MaterialDocument.h"
#include "Scene/Serialization/PrefabDocument.h"
#include "Scene/Serialization/SceneAssetRef.h"
#include "Script/Lua/LuaScriptAssetRef.h"

#include <optional>

namespace ya
{

EditorContentOpenerRegistry& EditorContentOpenerRegistry::get()
{
    static EditorContentOpenerRegistry registry = [] {
        EditorContentOpenerRegistry created;
        registerBuiltinContentOpeners(created);
        return created;
    }();
    return registry;
}

void EditorContentOpenerRegistry::registerOpener(type_index_t refType, EditorContentOpener opener)
{
    if (!opener) {
        return;
    }
    for (FEditorContentOpener& entry : _openers) {
        if (entry.refType == refType) {
            entry.open = std::move(opener);
            return;
        }
    }
    _openers.push_back(FEditorContentOpener{
        .refType = refType,
        .open    = std::move(opener),
    });
}

const EditorContentOpener* EditorContentOpenerRegistry::openerForPath(std::string_view utf8Path) const
{
    if (utf8Path.empty()) {
        return nullptr;
    }
    const std::optional<AssetTypeDesc> type = AssetTypeRegistry::get().findByPath(std::string(utf8Path));
    if (!type) {
        return nullptr;
    }
    for (const FEditorContentOpener& entry : _openers) {
        if (entry.refType == type->refType) {
            return &entry.open;
        }
    }
    return nullptr;
}

void registerBuiltinContentOpeners(EditorContentOpenerRegistry& registry)
{
    registry.registerOpener(type_index_v<SceneAssetRef>, [](EditorLayer& layer, std::string utf8Path) {
        layer.cmdLoadScene(std::move(utf8Path));
    });
    registry.registerOpener(type_index_v<PrefabAssetRef>, [](EditorLayer& layer, std::string utf8Path) {
        (void)instantiatePrefabAsset(layer, std::move(utf8Path));
    });
    registry.registerOpener(type_index_v<LuaScriptAssetRef>, [](EditorLayer& layer, std::string utf8Path) {
        (void)layer.openDocumentEditor(EEditorDocumentKind::Script, std::move(utf8Path));
    });
    registry.registerOpener(type_index_v<UIDocumentAssetRef>, [](EditorLayer& layer, std::string utf8Path) {
        // One funnel for every UI entry (content browser, inspector, hierarchy
        // context menu): it loads the designer session, binds the UI page and
        // raises the tab.
        std::string assetPath = utf8Path;
        if (VirtualFileSystem* vfs = VirtualFileSystem::get()) {
            const std::string vfsPath = vfs->toVfsPath(assetPath);
            if (!vfsPath.empty()) {
                assetPath = vfsPath;
            }
        }
        (void)layer.openDocumentEditor(EEditorDocumentKind::UI, std::move(assetPath));
    });
    registry.registerOpener(type_index_v<MaterialAssetRef>, [](EditorLayer& layer, std::string utf8Path) {
        (void)layer.openDocumentEditor(EEditorDocumentKind::Material, std::move(utf8Path));
    });
    registry.registerOpener(type_index_v<SpriteAnimationSetRef>, [](EditorLayer& layer, std::string utf8Path) {
        std::string assetPath = SpriteAnimationSetEditModel::canonicalAssetPath(utf8Path);
        if (assetPath.empty()) {
            assetPath = std::move(utf8Path);
        }
        layer.requestOpenAnimationSet(std::move(assetPath));
    });
    // Data, not a new editor document: the sequence tab is where the document is
    // played, so the opener only queues the path and raises that tab.
    registry.registerOpener(type_index_v<SequenceAssetRef>, [](EditorLayer& layer, std::string utf8Path) {
        layer.requestOpenSequence(std::move(utf8Path));
    });
}

} // namespace ya

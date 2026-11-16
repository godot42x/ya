#include "GameEditor/UI/Ops/EditorPrefabOps.h"

#include "Core/Os/File.h"
#include "Core/Reflection/ReflectionSerializer.h"
#include "Core/System/Path.h"
#include "Core/System/VirtualFileSystem.h"
#include "ECS/Entity.h"
#include "ECS/ECSRegistry.h"
#include "GameEditor/EditorLayer.h"
#include "Hierarchy/Node.h"
#include "Scene/Core/Scene.h"
#include "Scene/Serialization/SceneSerializer.h"

#include <filesystem>

namespace ya
{
namespace
{

std::shared_ptr<FPrefabDocument> loadPrefabDocument(std::string_view spelling)
{
    VirtualFileSystem* vfs = VirtualFileSystem::get();
    if (vfs == nullptr || spelling.empty()) {
        return nullptr;
    }
    std::string text;
    if (!vfs->readFileToString(std::string(spelling), text)) {
        return nullptr;
    }
    std::string error;
    std::shared_ptr<FPrefabDocument> document = PrefabDocumentTraits::parse(text, error);
    if (!document) {
        YA_CORE_ERROR("Prefab: cannot load '{}': {}", spelling, error);
    }
    return document;
}

std::string canonicalVfsPath(std::string utf8Path)
{
    VirtualFileSystem* vfs = VirtualFileSystem::get();
    if (vfs == nullptr) {
        return utf8Path;
    }
    const std::string mapped = vfs->toVfsPath(utf8Path);
    return mapped.empty() ? utf8Path : mapped;
}

} // namespace

bool instantiatePrefabAsset(EditorLayer& layer, std::string utf8Path)
{
    Scene* scene = layer.getHierarchyScene();
    if (scene == nullptr) {
        return false;
    }
    const std::string assetPath = canonicalVfsPath(std::move(utf8Path));
    const std::shared_ptr<FPrefabDocument> document = loadPrefabDocument(assetPath);
    if (!document) {
        return false;
    }
    const FPrefabNode* rootNode = document->findNode(document->root);
    if (rootNode == nullptr) {
        return false;
    }

    Node* parent = scene->getRootNode();
    if (!layer.getSelections().empty()) {
        if (Node* selected = scene->getNodeByEntity(layer.getSelections().front())) {
            parent = selected;
        }
    }
    Node* node = scene->createNode3D(rootNode->name.empty() ? "Prefab" : rootNode->name, parent);
    if (node == nullptr || node->getEntity() == nullptr) {
        return false;
    }
    Entity* entity = node->getEntity();
    auto* instance = entity->addComponent<PrefabInstanceComponent>();
    instance->prefab.setAssetId(document->header.uuid, assetPath);
    expandPrefabInstance(*scene, *entity, *instance, *document);
    // The root transform is the instance's placement. Register it at creation
    // so a script that moves the root during Play cannot become the first
    // saved "default" on the next save.
    for (const char* field : {"_position", "_rotation", "_scale"}) {
        (void)recordPrefabOverride(*entity, "TransformComponent", field);
    }
    layer.selectEntity(entity);
    layer.notifyHierarchyChanged();
    return true;
}

bool recordPrefabOverride(Entity& entity, std::string_view componentName, std::string_view fieldName)
{
    Scene* scene = entity.getScene();
    const auto* marker = entity.tryGetComponent<PrefabNodeComponent>();
    if (scene == nullptr || marker == nullptr || componentName.empty() || fieldName.empty()) {
        return false;
    }
    Entity* instanceRoot = scene->getEntityByUUID(marker->instanceRoot);
    auto* instance = instanceRoot ? instanceRoot->tryGetComponent<PrefabInstanceComponent>() : nullptr;
    if (instance == nullptr) {
        return false;
    }

    const auto typeIndex = ECSRegistry::get().getTypeIndex(FName(std::string(componentName)));
    if (!typeIndex) {
        return false;
    }
    void* component = ECSRegistry::get().getComponent(*typeIndex, *entity.getRegistry(), entity.getHandle());
    if (component == nullptr) {
        return false;
    }
    // Untrimmed: an explicit edit is an override even when it equals the
    // reflected default (for example setting a transform back to zero).
    const nlohmann::json componentJson = ReflectionSerializer::serializeByRuntimeReflection(
        component, *typeIndex, std::string(componentName));
    const auto fieldIt = componentJson.find(std::string(fieldName));
    if (fieldIt == componentJson.end()) {
        return false;
    }
    instance->setOverride(marker->nodeId, std::string(componentName), std::string(fieldName), *fieldIt);
    return true;
}

bool revertPrefabOverride(EditorLayer& layer, Entity& entity, std::string_view componentName,
                          std::string_view fieldName)
{
    Scene* scene = entity.getScene();
    const auto* marker = entity.tryGetComponent<PrefabNodeComponent>();
    if (scene == nullptr || marker == nullptr) {
        return false;
    }
    Entity* instanceRoot = scene->getEntityByUUID(marker->instanceRoot);
    auto* instance = instanceRoot ? instanceRoot->tryGetComponent<PrefabInstanceComponent>() : nullptr;
    if (instance == nullptr) {
        return false;
    }
    if (!instance->revertOverride(marker->nodeId, componentName, fieldName)) {
        return false;
    }
    std::shared_ptr<FPrefabDocument> document = instance->prefab.getShared();
    if (!document) {
        document = loadPrefabDocument(instance->prefab.getHint().empty() ? instance->prefab.getPath()
                                                                        : instance->prefab.getHint());
    }
    if (document) {
        expandPrefabInstance(*scene, *instanceRoot, *instance, *document);
    }
    layer.notifyHierarchyChanged();
    return true;
}

bool saveEntitySubtreeAsPrefab(Entity& root, std::string_view assetPath, std::string& error)
{
    Scene* scene = root.getScene();
    if (scene == nullptr) {
        error = "entity has no scene";
        return false;
    }
    Node* node = scene->getNodeByEntity(&root);
    if (node == nullptr) {
        error = "entity has no node";
        return false;
    }
    FPrefabDocument document;
    if (!capturePrefabDocument(*scene, node, document, error)) {
        return false;
    }
    const FPathParseResult parsed = FPath::parse(assetPath);
    if (parsed.issue != EPathIssue::None) {
        error = "invalid asset path";
        return false;
    }
    VirtualFileSystem* vfs = VirtualFileSystem::get();
    const FMountPoint* mount = vfs ? vfs->getMountPoint(parsed.path.mount) : nullptr;
    if (mount == nullptr) {
        error = "unknown mount";
        return false;
    }
    const std::filesystem::path hostPath = mount->root / parsed.path.relative;
    std::error_code fsError;
    std::filesystem::create_directories(hostPath.parent_path(), fsError);
    if (fsError) {
        error = fsError.message();
        return false;
    }
    const std::string text = serializePrefabDocumentJson(document).dump(2);
    if (Os::writeFileAtomically(hostPath, text, error) != Os::EFileWriteResult::Written) {
        return false;
    }
    return true;
}

} // namespace ya

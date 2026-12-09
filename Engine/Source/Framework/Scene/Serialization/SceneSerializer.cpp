#include "Scene/Serialization/SceneSerializer.h"
#include "Core/Common/JsonFormat.h"
#include "Core/Profiling/Instrumentor.h"
#include "Core/Log.h"
#include "Core/Reflection/DeferredInitializer.h"
#include "Core/Reflection/ReflectionSerializer.h"
#include "Core/System/VirtualFileSystem.h"
#include "Resource/AssetManager.h"
#include "Scene3D/CompanionRegistry.h"
#include "Scene3D/TransformComponent.h"
#include "ECS/ComponentJson.h"
#include "ECS/ECSRegistry.h"
#include "ECS/Entity.h"
#include "Scene/Core/SceneWidgetEntry.h"
#include "Scene/Core/Scene.h"
#include "Scene/Serialization/PrefabInstance.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <unordered_map>
#include <vector>

namespace ya
{

namespace
{

constexpr double SCENE_JSON_FLOAT_EPSILON = 1e-6;
constexpr double SCENE_JSON_FLOAT_SCALE   = 1000000.0;

double normalizeSceneFloat(double value)
{
    const double rounded = std::round(value * SCENE_JSON_FLOAT_SCALE) / SCENE_JSON_FLOAT_SCALE;
    return std::abs(rounded) < SCENE_JSON_FLOAT_EPSILON ? 0.0 : rounded;
}

void normalizeSceneJsonNumbers(nlohmann::json& json)
{
    if (json.is_number_float()) {
        json = normalizeSceneFloat(json.get<double>());
        return;
    }

    if (json.is_array()) {
        for (auto& item : json) {
            normalizeSceneJsonNumbers(item);
        }
        return;
    }

    if (json.is_object()) {
        for (auto& [_, value] : json.items()) {
            normalizeSceneJsonNumbers(value);
        }
    }
}

void normalizeSceneJsonPaths(nlohmann::json& json)
{
    const auto normalizeStringField = [&](nlohmann::json& value, bool bAssetPath) {
        if (!value.is_string()) {
            return;
        }

        auto path = value.get<std::string>();
        if (path.empty()) {
            return;
        }

        value = bAssetPath ? AssetManager::normalizeAssetPath(path)
                           : AssetManager::normalizeScriptAssetPath(path);
    };

    if (json.is_array()) {
        for (auto& item : json) {
            normalizeSceneJsonPaths(item);
        }
        return;
    }

    if (!json.is_object()) {
        return;
    }

    for (auto& [key, value] : json.items()) {
        if (key == "scriptPath") {
            normalizeStringField(value, false);
            continue;
        }
        if (key == "filepath") {
            normalizeStringField(value, true);
            continue;
        }
        if (key == "files" && value.is_array()) {
            for (auto& entry : value) {
                normalizeStringField(entry, true);
            }
            continue;
        }

        normalizeSceneJsonPaths(value);
    }
}

// Drop reflected fields that still equal a default-constructed instance.
// Objects recurse (including `__base__`). An object that trims down to empty
// is removed when the default is also an object. Arrays compare as a whole.
// Returns true when `value` itself should be removed.
bool omitFieldsEqualToDefault(nlohmann::json& value, const nlohmann::json& defaults)
{
    if (value.is_object() && defaults.is_object()) {
        std::vector<std::string> drop;
        for (auto it = value.begin(); it != value.end(); ++it) {
            const auto found = defaults.find(it.key());
            if (found == defaults.end()) {
                continue;
            }
            if (omitFieldsEqualToDefault(it.value(), *found)) {
                drop.push_back(it.key());
            }
        }
        for (const std::string& key : drop) {
            value.erase(key);
        }
        return value.empty();
    }

    if (value.is_array() && defaults.is_array()) {
        return value == defaults;
    }

    if (value.is_object() || value.is_array() || defaults.is_object() || defaults.is_array()) {
        return false;
    }

    return value == defaults;
}

// Same serializeByRuntimeReflection path as the live component (typeIndex +
// name), cached per type so each entity does not construct another T{}.
// The pointer stays valid until the next cache insertion.
const nlohmann::json* cachedDefaultReflectionJson(ya::type_index_t typeIndex, const std::string& typeName)
{
    struct Entry
    {
        bool           bHasDefault = false;
        nlohmann::json json;
    };

    static std::unordered_map<ya::type_index_t, Entry> cache;
    if (const auto it = cache.find(typeIndex); it != cache.end()) {
        return it->second.bHasDefault ? &it->second.json : nullptr;
    }

    Entry entry;
    const auto* ops = ECSRegistry::get().getComponentOps(typeIndex);
    const std::shared_ptr<void> instance = ops ? ops->createDefaultInstance() : nullptr;
    if (instance) {
        entry.bHasDefault = true;
        entry.json = ReflectionSerializer::serializeByRuntimeReflection(instance.get(), typeIndex, typeName);
    }

    const auto it = cache.emplace(typeIndex, std::move(entry)).first;
    return it->second.bHasDefault ? &it->second.json : nullptr;
}

void trimReflectedDefaults(nlohmann::json& reflected, ya::type_index_t typeIndex, std::string_view typeName)
{
    if (const nlohmann::json* defaults = cachedDefaultReflectionJson(typeIndex, std::string(typeName))) {
        omitFieldsEqualToDefault(reflected, *defaults);
    }
}

/// An entity produced by prefab expansion (internal node, or an authored child
/// attached under one). The instance root is the only prefab entity written to
/// the flat entity list.
bool isExpandedPrefabEntity(Scene* scene, Entity* entity)
{
    if (entity == nullptr || scene == nullptr) {
        return false;
    }
    const auto* marker = entity->tryGetComponent<PrefabNodeComponent>();
    const uint64_t ownId = entity->tryGetComponent<IDComponent>() ? entity->tryGetComponent<IDComponent>()->_id.value : 0;
    if (marker != nullptr && marker->instanceRoot != ownId) {
        return true;
    }
    Node* node = scene->getNodeByEntity(entity);
    for (Node* parent = node ? node->getParent() : nullptr; parent != nullptr; parent = parent->getParent()) {
        if (Entity* parentEntity = parent->getEntity()) {
            if (parentEntity->tryGetComponent<PrefabInstanceComponent>() != nullptr) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

// std::unordered_map<std::string, ComponentSerializer>   SceneSerializer::_componentSerializers;
// std::unordered_map<std::string, ComponentDeserializer> SceneSerializer::_componentDeserializers;

// ============================================================================
// 保存/加载文件
// ============================================================================

bool SceneSerializer::saveToFile(const std::string& filepath)
{
    YA_PROFILE_FUNCTION_LOG();
    try {
        nlohmann::json j = serialize();
        normalizePaths(j);
        normalizeSceneJsonNumbers(j);
        VirtualFileSystem::get()->saveToFile(filepath, dumpJsonCompactLeaves(j));
        YA_CORE_INFO("Scene saved to: {}", filepath);
        return true;
    }
    catch (const std::exception& e) {
        YA_CORE_ERROR("Failed to save scene: {}", e.what());
        return false;
    }
}

namespace
{
/// The scene's identity when its document records no name: the file stem, so
/// "Content/Scenes/ShadowCascadeHigh.scene.json" becomes "ShadowCascadeHigh".
/// Same reduction the sequence binding uses, kept next to the load that needs
/// it rather than in a shared header neither side owns.
std::string sceneStemFromPath(const std::string& path)
{
    std::string stem = path;
    const std::size_t slash = stem.find_last_of("/\\");
    if (slash != std::string::npos) {
        stem.erase(0, slash + 1);
    }
    for (const char* suffix : {".scene.json", ".json", ".scene"}) {
        const std::size_t length = std::char_traits<char>::length(suffix);
        if (stem.size() > length && stem.compare(stem.size() - length, length, suffix) == 0) {
            stem.resize(stem.size() - length);
            break;
        }
    }
    return stem;
}
} // namespace

bool SceneSerializer::loadFromFile(const std::string& filepath)
{
    YA_PROFILE_FUNCTION_LOG();
    try {
        std::string content;
        VirtualFileSystem::get()->readFileToString(filepath, content);

        nlohmann::json j;
        j = nlohmann::json::parse(content);

        const bool bHasDocumentName = j.is_object() && j.contains("name") && j["name"].is_string() &&
                                      !j["name"].get<std::string>().empty();

        // Validate the whole document on a throwaway scene before touching the
        // caller's scene. deserialize() clears the target and rebuilds it in
        // place, so a document that fails partway through would otherwise
        // destroy the caller's scene and leave a half-built replacement behind.
        // Building into a scratch scene turns "does this document decode end to
        // end?" into a yes/no that costs nothing to abandon; the live scene is
        // only touched once it passes.
        {
            Scene           probeScene("__scene_load_probe__");
            SceneSerializer probe(&probeScene);
            probe.deserialize(j);
        }

        try {
            deserialize(j);
        }
        catch (...) {
            // The probe already proved the document decodes, so this is only
            // reachable if state changed between the two passes. Leave no
            // half-built replacement rather than a torn scene.
            _scene->clear();
            throw;
        }

        // A scene document that records no name still has an identity: its file
        // stem. Setting it here -- not in deserialize() -- keeps the JSON payload
        // the authority when it has one, while making "which scene is this"
        // answerable for documents that never wrote a name. Cross-scene checks
        // (a sequence bound to its authoring scene, for one) depend on it.
        if (!bHasDocumentName) {
            _scene->setName(sceneStemFromPath(filepath));
        }
        YA_CORE_INFO("Scene loaded from: {}", filepath);
        return true;
    }
    catch (const std::exception& e) {
        YA_CORE_ERROR("Failed to load scene: {}", e.what());
        return false;
    }
}

// ============================================================================
// Scene 序列化
// ============================================================================

nlohmann::json SceneSerializer::serialize()
{
    YA_PROFILE_FUNCTION();

    // Ensure all deferred reflection registrations are processed before serializing.
    // Template classes may trigger their registration during component construction
    // (e.g., when a scene is loaded), which queues deferred init lambdas. Without
    // this flush, parent-class reflection info may be missing from __base__ blocks.
    ::ya::reflection::DeferredInitializerQueue::instance().executeAll();

    nlohmann::json j;

    // Scene metadata
    j["version"] = "1.0";
    j["name"]    = _scene->getName();

    // ★ Step 1: 平铺序列化所有 Entities（跳过 scene_root）
    j["entities"]  = nlohmann::json::array();
    auto& registry = _scene->getRegistry();

    // 获取 scene_root 的 Entity handle（避免在循环中重复字符串比较）
    entt::entity sceneRootHandle = entt::null;
    if (_scene->_rootNode && _scene->_rootNode->getEntity()) {
        sceneRootHandle = _scene->_rootNode->getEntity()->getHandle();
    }

    std::vector<Entity*> entities;
    registry.view<entt::entity>(entt::exclude<CompanionInstanceComponent>).each([&](auto entityID)
                                                                           {
        Entity* entity = _scene->getEntityByEnttID(entityID);
        if (entity) {
            // ★ 跳过 scene_root Entity（使用句柄比较代替字符串比较，性能更好）
            if (entity->getHandle() == sceneRootHandle) {
                return;
            }

            entities.push_back(entity);
        } });

    std::sort(entities.begin(), entities.end(), [](const Entity* lhs, const Entity* rhs)
              {
        const auto* lhsIdComponent = lhs->getComponent<IDComponent>();
        const auto* rhsIdComponent = rhs->getComponent<IDComponent>();
        const uint64_t lhsId       = lhsIdComponent ? lhsIdComponent->_id.value : 0;
        const uint64_t rhsId       = rhsIdComponent ? rhsIdComponent->_id.value : 0;
        if (lhsId != rhsId) {
            return lhsId < rhsId;
        }
        return lhs->name < rhs->name; });

    {
        YA_PROFILE_SCOPE("SceneSerializer::SerializeEntities");
        for (Entity* entity : entities) {
            if (auto* instance = entity->tryGetComponent<PrefabInstanceComponent>()) {
                j["entities"].push_back(serializePrefabInstanceEntity(*entity, *instance));
                continue;
            }
            if (isExpandedPrefabEntity(_scene, entity)) {
                continue;
            }
            j["entities"].push_back(serializeEntity(entity));
        }
    }

    // ★ Step 2: 树状序列化 NodeTree（只存引用）
    Node* rootNode = _scene->getRootNode();
    if (rootNode && rootNode->hasChildren()) {
        j["nodeTree"]             = nlohmann::json::object();
        j["nodeTree"]["name"]     = rootNode->getName();
        j["nodeTree"]["children"] = nlohmann::json::array();

        YA_PROFILE_SCOPE("SceneSerializer::SerializeNodeTree");
        for (Node* child : rootNode->getChildren()) {
            const nlohmann::json childJson = serializeNodeTree(child);
            if (!childJson.empty()) {
                j["nodeTree"]["children"].push_back(childJson);
            }
        }
    }

    // ★ Step 3: Game UI authoring entries. The scene tree never contains UI
    // anymore; entries are the only authoring fact source.
    {
        YA_PROFILE_SCOPE("SceneSerializer::SerializeWidgetEntries");
        if (!_scene->_widgetEntries.empty()) {
            j["widgetEntries"] = nlohmann::json::array();
            for (const auto& entry : _scene->_widgetEntries) {
                j["widgetEntries"].push_back(entry.toJson());
            }
        }
    }

    return j;
}

void SceneSerializer::normalizePaths(nlohmann::json& j)
{
    normalizeSceneJsonPaths(j);
}

void SceneSerializer::deserialize(const nlohmann::json& j)
{
    YA_PROFILE_FUNCTION();

    auto normalizedJson = j;
    {
        YA_PROFILE_SCOPE("SceneSerializer::NormalizePaths");
        normalizePaths(normalizedJson);
    }

    // 清空当前场景
    {
        YA_PROFILE_SCOPE("SceneSerializer::ClearScene");
        _scene->clear();
    }

    // 设置场景名称
    if (normalizedJson.contains("name")) {
        _scene->setName(normalizedJson["name"].get<std::string>());
    }

    // ★ Step 1: 先反序列化所有 Entities（平铺创建）
    std::unordered_map<uint64_t, Entity*> entityMap; // uuid -> Entity*
    if (normalizedJson.contains("entities")) {
        YA_PROFILE_SCOPE("SceneSerializer::DeserializeEntities");
        for (const auto& entityJson : normalizedJson["entities"]) {
            Entity* entity = deserializeEntity(entityJson);
            if (entity) {
                uint64_t uuid   = entityJson["id"].get<uint64_t>();
                entityMap[uuid] = entity;
            }
        }
    }

    auto node = _scene->getRootNode();

    // ★ Step 2: 反序列化 NodeTree（重建树状结构）
    if (normalizedJson.contains("nodeTree")) {
        const auto& nodeTreeJson = normalizedJson["nodeTree"];
        if (nodeTreeJson.contains("children")) {
            YA_PROFILE_SCOPE("SceneSerializer::DeserializeNodeTree");
            for (const auto& childJson : nodeTreeJson["children"]) {
                deserializeNodeTree(childJson, node, entityMap);
            }
        }
    }

    // ★ Step 2.5: expand prefab instances now that the instance root node
    // exists. Expansion happens after nodeTree so the root keeps its authored
    // parent/order instead of racing createNode.
    YA_PROFILE_SCOPE("SceneSerializer::ExpandPrefabs");
    for (auto& [uuid, entity] : entityMap) {
        auto* instance = entity ? entity->tryGetComponent<PrefabInstanceComponent>() : nullptr;
        if (instance == nullptr) {
            continue;
        }
        const std::shared_ptr<FPrefabDocument> document = instance->prefab.getShared();
        if (!document) {
            YA_CORE_ERROR("Scene: prefab instance '{}' cannot load prefab {}",
                          entity->name, instance->prefab.getAssetId().toString());
            continue;
        }
        const FPrefabExpansionResult expanded = expandPrefabInstance(*_scene, *entity, *instance, *document);
        std::string childError;
        if (!deserializePrefabInstanceChildren(*_scene, *entity, instance->pendingChildren, *document,
                                               childError)) {
            YA_CORE_ERROR("Scene: prefab instance '{}' children: {}", entity->name, childError);
        }
        for (const std::string& unresolved : expanded.unresolvedOverrides) {
            YA_CORE_WARN("Scene: prefab instance '{}' unresolved override: {}", entity->name, unresolved);
        }
    }

    // ★ Step 3: Game UI authoring entries (new format). Legacy UI stored as
    // nodeType subtrees is converted to entries by the deserializer below.
    if (normalizedJson.contains("widgetEntries")) {
        YA_PROFILE_SCOPE("SceneSerializer::DeserializeWidgetEntries");
        const auto& entriesJson = normalizedJson["widgetEntries"];
        if (entriesJson.is_array()) {
            for (const auto& entryJson : entriesJson) {
                if (!entryJson.is_object()) {
                    continue;
                }
                SceneWidgetEntry entry = SceneWidgetEntry::fromJson(entryJson);
                if (!entry.entryId.empty() || !entry.documentPath.empty()) {
                    _scene->addWidgetEntry(std::move(entry));
                }
            }
        }
    }
}

// ============================================================================
// Entity 序列化
// ============================================================================

nlohmann::json SceneSerializer::serializeEntity(Entity* entity)
{
    YA_PROFILE_FUNCTION();

    nlohmann::json j;

    // Entity ID
    j["id"] = entity->getComponents<IDComponent>()._id.value; // uuid

    // ★ Entity 名字直接从 Entity 读取（不再从 Node 读取）
    j["name"] = entity->name.empty() ? "Entity" : entity->name;

    j["components"] = serializeComponents(entity);
    return j;
}

nlohmann::json SceneSerializer::serializeComponents(Entity* entity)
{
    nlohmann::json components = nlohmann::json::object();
    if (entity == nullptr) {
        return components;
    }

    auto&        registry   = _scene->getRegistry();
    entt::entity handle     = entity->getHandle();
    auto&        reg        = ECSRegistry::get();

    static std::unordered_set<FName> ignoredComponents = {
        FName("IDComponent"),
        FName("PrefabInstanceComponent"),
        FName("PrefabNodeComponent"),
    };

    for (auto& [name, typeIndex] : reg.getTypeIndexCache()) {
        if (ignoredComponents.contains(name)) {
            continue;
        }

        void* componentPtr = reg.getComponent(name, registry, handle);
        if (!componentPtr) {
            continue;
        }

        const auto*       ops      = reg.getComponentOps(typeIndex);
        const std::string typeName = name.toString();
        // Only the reflection payload is trimmed. Custom output is appended
        // afterwards and is kept even when every reflected field is default.
        nlohmann::json componentJson = assembleComponentJson(componentPtr,
                                                             typeIndex,
                                                             typeName,
                                                             ops ? &trimReflectedDefaults : nullptr);

        components[name.toString()] = std::move(componentJson);
    }
    return components;
}

Entity* SceneSerializer::deserializeEntity(const nlohmann::json& j)
{
    YA_PROFILE_FUNCTION();

    // ★ 只创建 Entity（不创建 Node，Node 由 NodeTree 反序列化时创建）
    std::string name = j["name"].get<std::string>();
    uint64_t    uuid = j["id"].get<uint64_t>();

    Entity* entity = _scene->createEntityWithUUID(uuid, name);
    if (!entity) {
        YA_CORE_ERROR("Failed to create entity '{}'", name);
        return nullptr;
    }

    if (j.contains("prefab")) {
        auto instance = entity->addComponent<PrefabInstanceComponent>();
        std::string error;
        if (!deserializePrefabInstanceFields(j, *instance, error)) {
            YA_CORE_ERROR("Prefab instance '{}': {}", name, error);
            return entity;
        }
        instance->pendingChildren = j.value("children", nlohmann::json::array());
        // The instance root must be a Node3D before deserializeNodeTree creates
        // it: createNode() picks Node3D only when the entity already owns a
        // TransformComponent. Without this, Node3D children cache a null parent
        // transform and the root's placement never reaches the subtree.
        if (!entity->hasComponent<TransformComponent>()) {
            entity->addComponent<TransformComponent>();
        }
        return entity;
    }

    deserializeComponents(entity, j.value("components", nlohmann::json::object()));
    return entity;
}

void SceneSerializer::deserializeComponents(Entity* entity, const nlohmann::json& components)
{
    YA_PROFILE_FUNCTION();

    if (entity == nullptr || !components.is_object() || components.empty()) {
        return;
    }

    static std::unordered_set<FName> ignoredComponents = {
        FName("IDComponent"),
        FName("PrefabInstanceComponent"),
        FName("PrefabNodeComponent"),
    };

    auto& reg = ECSRegistry::get();
    std::vector<std::string> unknownTypes;
    for (auto& [typeName, componentJ] : components.items()) {
        if (ignoredComponents.contains(FName(typeName))) {
            continue;
        }
        const std::string profileName = "SceneSerializer::Component/" + typeName;
        YA_PROFILE_SCOPE(profileName.c_str());
        auto typeIndex = reg.getTypeIndex(FName(typeName));
        if (typeIndex) {
            auto  id = *typeIndex;
            auto& registry = _scene->getRegistry();
            auto  cls      = ClassRegistry::instance().getClass(id);
            const std::string_view className = cls ? std::string_view(cls->name) : std::string_view(typeName);

            // Re-expansion applies a component map onto entities that already
            // own some of those components (createNode3D installs Transform).
            // EntT's emplace requires "not present"; calling addComponent on
            // an existing component corrupts the sparse set.
            void* componentPtr = reg.getComponent(id, registry, entity->getHandle());
            const bool existed = componentPtr != nullptr;
            if (!existed) {
                componentPtr = reg.addComponent(id, registry, entity->getHandle(), entity);
            }
            ::ya::reflection::DeferredInitializerQueue::instance().executeAll();
            if (componentPtr == nullptr) {
                continue;
            }
            if (existed) {
                // Reset only reflected fields from a default instance. Keeping
                // the component object preserves Transform's Node3D bindings
                // (_cachedParentTC, dirty callbacks) and every _owner pointer.
                const auto* ops = reg.getComponentOps(id);
                if (ops != nullptr) {
                    if (const std::shared_ptr<void> defaults = ops->createDefaultInstance()) {
                        const nlohmann::json defaultJson =
                            ReflectionSerializer::serializeByRuntimeReflection(defaults.get(), id, std::string(className));
                        readComponentJson(componentPtr, id, defaultJson, className);
                    }
                }
            }
            readComponentJson(componentPtr, id, componentJ, className);
            if (typeName == "TransformComponent") {
                if (auto* transform = static_cast<TransformComponent*>(componentPtr)) {
                    transform->markLocalDirty();
                }
            }
            if (auto* component = static_cast<IComponent*>(componentPtr)) {
                if (existed) {
                    component->onEdit();
                }
                else {
                    component->onPostSerialize();
                }
            }
        }
        else {
            // Not "ignore what this build does not know": the entity would come back thinner than
            // it was authored, render wrong, and -- because saving writes what is loaded -- lose the
            // component permanently the first time anyone re-saves the scene.
            unknownTypes.emplace_back(typeName);
        }
    }

    if (!unknownTypes.empty()) {
        std::string joined;
        for (const std::string& typeName : unknownTypes) {
            if (!joined.empty()) {
                joined += ", ";
            }
            joined += typeName;
        }
        uint64_t uuid = 0;
        if (const auto* id = entity->tryGetComponent<IDComponent>()) {
            uuid = id->_id.value;
        }
        throw std::runtime_error(std::format(
            "entity {} carries component type(s) this build does not register: {}; loading it would "
            "produce an entity thinner than the one that was authored",
            uuid, joined));
    }
}

// ============================================================================
// NodeTree 序列化（树状结构，只存引用）
// ============================================================================

nlohmann::json SceneSerializer::serializeNodeTree(Node* node)
{
    YA_PROFILE_FUNCTION();

    if (!node) {
        return nlohmann::json();
    }
    nlohmann::json j;
    j["name"] = node->getName();

    // ★ 如果 Node 关联了 Entity，存储 Entity 的 UUID 引用
    Entity* entity = node->getEntity();
    if (entity) {
        if (auto idComp = entity->getComponent<IDComponent>()) {
            j["entityRef"] = idComp->_id.value;
        }
    }
    // Recurse into authored children. Companions are skipped, and a node whose
    // only children are companions writes no key: deserialize treats a missing
    // `children` the same as an empty array.
    if (node->hasChildren()) {
        nlohmann::json children = nlohmann::json::array();
        for (Node* child : node->getChildren()) {
            if (Entity* childEntity = child->getEntity()) {
                if (_scene->getRegistry().any_of<CompanionInstanceComponent>(childEntity->getHandle())) {
                    continue;
                }
                if (const auto* marker = childEntity->tryGetComponent<PrefabNodeComponent>()) {
                    const uint64_t ownId = childEntity->tryGetComponent<IDComponent>()
                                               ? childEntity->tryGetComponent<IDComponent>()->_id.value
                                               : 0;
                    if (marker->instanceRoot != ownId) {
                        continue;
                    }
                }
                if (node->getEntity() != nullptr &&
                    node->getEntity()->tryGetComponent<PrefabInstanceComponent>() != nullptr) {
                    // External children of an instance live in the instance
                    // entry's children, not in the scene node tree.
                    continue;
                }
            }
            const nlohmann::json childJson = serializeNodeTree(child);
            if (!childJson.empty()) {
                children.push_back(childJson);
            }
        }
        if (!children.empty()) {
            j["children"] = std::move(children);
        }
    }

    return j;
}

void SceneSerializer::deserializeNodeTree(const nlohmann::json& j, Node* parent,
                                          const std::unordered_map<uint64_t, Entity*>& entityMap)
{
    YA_PROFILE_FUNCTION();

    if (!j.contains("name")) {
        return;
    }

    std::string name   = j["name"].get<std::string>();
    Entity*     entity = nullptr;

    // ★ 如果有 entityRef，从 entityMap 中查找对应的 Entity
    if (j.contains("entityRef")) {
        uint64_t uuid = j["entityRef"].get<uint64_t>();
        auto     it   = entityMap.find(uuid);
        if (it != entityMap.end()) {
            entity = it->second;
            entity->setName(name);
        }
        else {
            YA_CORE_WARN("NodeTree: Entity with UUID {} not found in entityMap", uuid);
        }
    }

    Node* node = nullptr;
    if (!node) {
        node = _scene->createNode(name, parent, entity);
    }

    if (!node) {
        YA_CORE_ERROR("Failed to create node '{}'", name);
        return;
    }

    if (j.contains("children")) {
        for (const auto& childJson : j["children"]) {
            deserializeNodeTree(childJson, node, entityMap);
        }
    }
}

} // namespace ya

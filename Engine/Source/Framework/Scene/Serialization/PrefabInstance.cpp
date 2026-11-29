#include "Scene3D/TransformComponent.h"
#include "Scene/Serialization/PrefabInstance.h"

#include "Core/Common/AssetRefJson.h"
#include "Core/Common/JsonDocument.h"
#include "Core/Log.h"
#include "Core/Reflection/ReflectionSerializer.h"
#include "Core/UUID.h"
#include "ECS/ComponentJson.h"
#include "ECS/ECSRegistry.h"
#include "ECS/Entity.h"
#include "Hierarchy/Node.h"
#include "Scene/Core/Scene.h"
#include "Scene/Serialization/SceneSerializer.h"

#include <algorithm>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace ya
{

namespace
{

bool componentFieldExists(std::string_view componentName, std::string_view fieldName)
{
    const Class* componentClass = ClassRegistry::instance().getClass(std::string(componentName));
    if (componentClass == nullptr) {
        return false;
    }
    return componentClass->getProperty(std::string(fieldName)) != nullptr;
}

bool applyComponentField(Entity& entity, std::string_view componentName, std::string_view fieldName,
                         const nlohmann::json& value)
{
    void* component = nullptr;
    auto& registry = ECSRegistry::get();
    const auto typeIndex = registry.getTypeIndex(FName(componentName));
    if (typeIndex) {
        component = registry.getComponent(FName(componentName), *entity.getRegistry(), entity.getHandle());
    }
    if (component == nullptr) {
        return false;
    }
    nlohmann::json partial = nlohmann::json::object();
    partial[std::string(fieldName)] = value;
    readComponentJson(component, *typeIndex, partial, componentName);
    if (auto* iComponent = static_cast<IComponent*>(component)) {
        iComponent->onEdit();
    }
    return true;
}


void removeComponentsNotIn(const FPrefabNode& node, Entity& entity)
{
    auto& reg      = ECSRegistry::get();
    auto& registry = *entity.getRegistry();
    const auto handle = entity.getHandle();

    for (const auto& [name, typeIndex] : reg.getTypeIndexCache()) {
        const std::string text = name.toString();
        if (text == "IDComponent" || text == "TransformComponent" ||
            text == "PrefabInstanceComponent" || text == "PrefabNodeComponent") {
            continue;
        }
        if (node.components.contains(text)) {
            continue;
        }
        if (reg.hasComponent(typeIndex, registry, handle)) {
            reg.removeComponent(typeIndex, registry, handle);
        }
    }

    // Node3D always owns TransformComponent. A prefab node that omits it still
    // means "identity transform"; reset only the reflected fields.
    if (!node.components.contains("TransformComponent")) {
        if (const auto transformType = reg.getTypeIndex(FName("TransformComponent"))) {
            if (void* transform = reg.getComponent(*transformType, registry, handle)) {
                nlohmann::json defaults = nlohmann::json::object();
                defaults["_position"] = {0.0f, 0.0f, 0.0f};
                defaults["_rotation"] = {0.0f, 0.0f, 0.0f};
                defaults["_scale"]    = {1.0f, 1.0f, 1.0f};
                readComponentJson(transform, *transformType, defaults, "TransformComponent");
            }
        }
    }
}

void applyNodeComponents(Scene& scene, Entity& entity, const FPrefabNode& node)
{
    removeComponentsNotIn(node, entity);
    SceneSerializer serializer(&scene);
    serializer.deserializeComponents(&entity, node.components);
}

void addAndApplyComponent(Scene& scene, Entity& entity, std::string_view componentName, const nlohmann::json& json)
{
    (void)scene;
    void* component = entity.addComponentByName(std::string(componentName));
    if (component == nullptr) {
        return;
    }
    const auto typeIndex = ECSRegistry::get().getTypeIndex(FName(componentName));
    if (typeIndex) {
        readComponentJson(component, *typeIndex, json, componentName);
    }
    if (auto* iComponent = static_cast<IComponent*>(component)) {
        iComponent->onEdit();
    }
}

std::string rootNodeIdOf(Entity& instanceRoot)
{
    if (const auto* marker = instanceRoot.tryGetComponent<PrefabNodeComponent>()) {
        return marker->nodeId;
    }
    return {};
}

nlohmann::json serializeChildren(SceneSerializer& serializer, Node& parent, uint64_t instanceRootId,
                                 const std::string& nearestPrefabNode)
{
    nlohmann::json children = nlohmann::json::array();
    for (Node* child : parent.getChildren()) {
        Entity* entity = child->getEntity();
        if (entity == nullptr) {
            continue;
        }
        const auto* marker = entity->tryGetComponent<PrefabNodeComponent>();
        if (marker != nullptr && marker->instanceRoot == instanceRootId) {
            // Internal expansion node: write its external descendants under
            // the nearest authored node, never the internal node itself.
            nlohmann::json nested = serializeChildren(serializer, *child, instanceRootId, marker->nodeId);
            for (auto& entry : nested) {
                children.push_back(std::move(entry));
            }
            continue;
        }

        nlohmann::json entry = nlohmann::json::object();
        if (const auto* id = entity->tryGetComponent<IDComponent>()) {
            entry["id"] = id->_id.value;
        }
        entry["name"] = entity->name;
        if (!nearestPrefabNode.empty()) {
            entry["parentNode"] = nearestPrefabNode;
        }
        entry["components"] = serializer.serializeComponents(entity);
        // Nested authored children attach to this external entity, not to the
        // prefab node; leaving parentNode empty makes the loader use the
        // current fallback parent.
        nlohmann::json nested = serializeChildren(serializer, *child, instanceRootId, std::string());
        if (!nested.empty()) {
            entry["children"] = std::move(nested);
        }
        children.push_back(std::move(entry));
    }
    return children;
}

} // namespace

bool PrefabInstanceComponent::hasOverride(std::string_view nodeId, std::string_view componentName,
                                          std::string_view fieldName) const
{
    const auto nodeIt = overrides.find(std::string(nodeId));
    if (nodeIt == overrides.end()) {
        return false;
    }
    const auto componentIt = nodeIt->second.find(std::string(componentName));
    if (componentIt == nodeIt->second.end()) {
        return false;
    }
    return componentIt->second.contains(std::string(fieldName));
}

const nlohmann::json* PrefabInstanceComponent::findOverride(std::string_view nodeId, std::string_view componentName,
                                                            std::string_view fieldName) const
{
    const auto nodeIt = overrides.find(std::string(nodeId));
    if (nodeIt == overrides.end()) {
        return nullptr;
    }
    const auto componentIt = nodeIt->second.find(std::string(componentName));
    if (componentIt == nodeIt->second.end()) {
        return nullptr;
    }
    const auto fieldIt = componentIt->second.find(std::string(fieldName));
    return fieldIt == componentIt->second.end() ? nullptr : &fieldIt->second;
}

void PrefabInstanceComponent::setOverride(std::string nodeId, std::string componentName, std::string fieldName,
                                          nlohmann::json value)
{
    overrides[std::move(nodeId)][std::move(componentName)][std::move(fieldName)] = std::move(value);
}

bool PrefabInstanceComponent::revertOverride(std::string_view nodeId, std::string_view componentName,
                                             std::string_view fieldName)
{
    const auto nodeIt = overrides.find(std::string(nodeId));
    if (nodeIt == overrides.end()) {
        return false;
    }
    const auto componentIt = nodeIt->second.find(std::string(componentName));
    if (componentIt == nodeIt->second.end()) {
        return false;
    }
    const auto erased = componentIt->second.erase(std::string(fieldName));
    if (componentIt->second.empty()) {
        nodeIt->second.erase(componentIt);
    }
    if (nodeIt->second.empty()) {
        overrides.erase(nodeIt);
    }
    return erased != 0;
}

std::vector<std::string> PrefabInstanceComponent::unresolvedOverrides(const FPrefabDocument& document) const
{
    std::vector<std::string> unresolved;
    for (const auto& [nodeId, components] : overrides) {
        const FPrefabNode* node = document.findNode(nodeId);
        for (const auto& [componentName, fields] : components) {
            if (node == nullptr) {
                unresolved.push_back(nodeId + "/" + componentName + " (missing node)");
                continue;
            }
            if (!node->components.contains(componentName)) {
                unresolved.push_back(nodeId + "/" + componentName + " (missing component)");
                continue;
            }
            for (const auto& [fieldName, _] : fields) {
                if (!componentFieldExists(componentName, fieldName)) {
                    unresolved.push_back(nodeId + "/" + componentName + "." + fieldName + " (missing field)");
                }
            }
        }
    }
    for (const auto& [nodeId, components] : addedComponents) {
        if (document.findNode(nodeId) == nullptr) {
            unresolved.push_back(nodeId + "/addedComponents (missing node)");
            continue;
        }
        for (const auto& [componentName, _] : components) {
            if (ClassRegistry::instance().getClass(componentName) == nullptr) {
                unresolved.push_back(nodeId + "/addedComponents." + componentName + " (missing component)");
            }
        }
    }
    return unresolved;
}

FPrefabExpansionResult expandPrefabInstance(Scene& scene, Entity& instanceRoot, PrefabInstanceComponent& instance,
                                            const FPrefabDocument& document)
{
    FPrefabExpansionResult result;
    result.root = &instanceRoot;

    if (document.findNode(document.root) == nullptr) {
        YA_CORE_ERROR("Prefab expansion: document has no root node '{}'", document.root);
        return result;
    }

    const uint64_t rootId = instanceRoot.getComponent<IDComponent>()->_id.value;
    Node* rootNode = scene.getNodeByEntity(&instanceRoot);
    if (rootNode == nullptr) {
        rootNode = scene.createNode3D(instanceRoot.name, nullptr, &instanceRoot);
    }
    if (rootNode == nullptr) {
        YA_CORE_ERROR("Prefab expansion: cannot create instance root node");
        return result;
    }

    std::unordered_map<std::string, Node*> existing;
    std::vector<Node*> stack{rootNode};
    while (!stack.empty()) {
        Node* node = stack.back();
        stack.pop_back();
        if (Entity* entity = node->getEntity()) {
            if (const auto* marker = entity->tryGetComponent<PrefabNodeComponent>();
                marker && marker->instanceRoot == rootId) {
                existing[marker->nodeId] = node;
            }
        }
        for (Node* child : node->getChildren()) {
            stack.push_back(child);
        }
    }

    std::unordered_map<std::string, Node*> expanded;
    std::unordered_map<std::string, const FPrefabNode*> byId;
    for (const FPrefabNode& node : document.nodes) {
        byId[node.id] = &node;
    }

    const std::function<bool(const FPrefabNode&, Node*)> expandNode = [&](const FPrefabNode& node,
                                                                          Node* parentNode) -> bool {
        if (expanded.contains(node.id)) {
            return true;
        }
        if (std::find(instance.removedNodes.begin(), instance.removedNodes.end(), node.id) !=
            instance.removedNodes.end()) {
            return true;
        }
        Node* nodePtr = nullptr;
        Entity* entity = nullptr;
        if (node.id == document.root) {
            nodePtr = rootNode;
            entity = &instanceRoot;
            if (parentNode == nullptr) {
                parentNode = rootNode->getParent();
            }
        }
        else {
            const auto it = existing.find(node.id);
            if (it != existing.end()) {
                nodePtr = it->second;
                entity = nodePtr->getEntity();
            }
        }

        if (nodePtr == nullptr) {
            nodePtr = scene.createNode3D(node.name, parentNode, nullptr);
            if (nodePtr == nullptr) {
                return false;
            }
            entity = nodePtr->getEntity();
        }
        else if (node.id != document.root && nodePtr->getParent() != parentNode) {
            nodePtr->setParent(parentNode);
        }

        if (entity == nullptr) {
            return false;
        }
        applyNodeComponents(scene, *entity, node);
        if (auto* marker = entity->tryGetComponent<PrefabNodeComponent>()) {
            marker->instanceRoot = rootId;
            marker->nodeId = node.id;
        }
        else {
            auto* newMarker = entity->addComponent<PrefabNodeComponent>();
            newMarker->instanceRoot = rootId;
            newMarker->nodeId = node.id;
        }
        expanded[node.id] = nodePtr;
        result.entities.push_back(entity);

        for (const FPrefabNode& child : document.nodes) {
            if (!child.parent.empty() && child.parent == node.id) {
                if (!expandNode(child, nodePtr)) {
                    return false;
                }
            }
        }
        return true;
    };

    const FPrefabNode* rootDocumentNode = document.findNode(document.root);
    if (rootDocumentNode == nullptr || !expandNode(*rootDocumentNode, rootNode->getParent())) {
        return result;
    }

    // Drop internal nodes that no longer exist in the prefab document. Move
    // authored (external) children back to the instance root first; destroying
    // an internal node must never take user-attached objects with it.
    std::vector<Node*> stale;
    for (const auto& [nodeId, node] : existing) {
        if (nodeId == document.root || expanded.contains(nodeId)) {
            continue;
        }
        if (node != nullptr) {
            stale.push_back(node);
        }
    }
    for (Node* node : stale) {
        bool ancestorStale = false;
        for (Node* parent = node->getParent(); parent != nullptr; parent = parent->getParent()) {
            if (std::find(stale.begin(), stale.end(), parent) != stale.end()) {
                ancestorStale = true;
                break;
            }
        }
        if (ancestorStale) {
            continue;
        }
        const std::vector<Node*> children = node->getChildren();
        for (Node* child : children) {
            Entity* childEntity = child->getEntity();
            const auto* marker = childEntity ? childEntity->tryGetComponent<PrefabNodeComponent>() : nullptr;
            if (marker == nullptr || marker->instanceRoot != rootId) {
                child->setParent(rootNode);
            }
        }
        scene.destroyNode(node);
    }

    // Explicit removedNodes (the document still contains the node).
    for (const std::string& removed : instance.removedNodes) {
        if (removed == document.root) {
            continue;
        }
        const auto it = expanded.find(removed);
        if (it == expanded.end() || it->second == nullptr) {
            continue;
        }
        Node* node = it->second;
        const std::vector<Node*> children = node->getChildren();
        for (Node* child : children) {
            Entity* childEntity = child->getEntity();
            const auto* marker = childEntity ? childEntity->tryGetComponent<PrefabNodeComponent>() : nullptr;
            if (marker == nullptr || marker->instanceRoot != rootId) {
                child->setParent(rootNode);
            }
        }
        scene.destroyNode(node);
        expanded.erase(it);
    }

    // Added components run after the prefab base, then explicit overrides.
    for (const auto& [nodeId, components] : instance.addedComponents) {
        const auto nodeIt = expanded.find(nodeId);
        if (nodeIt == expanded.end()) {
            result.unresolvedOverrides.push_back(nodeId + "/addedComponents (missing node)");
            continue;
        }
        Entity* entity = nodeIt->second->getEntity();
        if (entity == nullptr) {
            continue;
        }
        for (const auto& [componentName, componentJson] : components) {
            addAndApplyComponent(scene, *entity, componentName, componentJson);
        }
    }

    for (const auto& [nodeId, components] : instance.overrides) {
        const auto nodeIt = expanded.find(nodeId);
        if (nodeIt == expanded.end()) {
            result.unresolvedOverrides.push_back(nodeId + " (missing node)");
            continue;
        }
        Entity* entity = nodeIt->second->getEntity();
        if (entity == nullptr) {
            continue;
        }
        for (const auto& [componentName, fields] : components) {
            for (const auto& [fieldName, value] : fields) {
                if (!componentFieldExists(componentName, fieldName) ||
                    !applyComponentField(*entity, componentName, fieldName, value)) {
                    result.unresolvedOverrides.push_back(nodeId + "/" + componentName + "." + fieldName);
                }
            }
        }
    }

    // An override writes reflected fields without going through the setters.
    // The expanded graph already exists, so the dirty callback installed by
    // Node3D cannot be relied on yet: mark every expanded transform, otherwise
    // a moved prefab root leaves its children at the old world matrix.
    for (const auto& [nodeId, node] : expanded) {
        (void)nodeId;
        if (node != nullptr && node->getEntity() != nullptr) {
            if (auto* transform = node->getEntity()->tryGetComponent<TransformComponent>();
                transform != nullptr) {
                transform->markDirty();
            }
        }
    }

    const std::vector<std::string> remaining = instance.unresolvedOverrides(document);
    for (const std::string& entry : remaining) {
        if (std::find(result.unresolvedOverrides.begin(), result.unresolvedOverrides.end(), entry) ==
            result.unresolvedOverrides.end()) {
            result.unresolvedOverrides.push_back(entry);
        }
    }
    instance._expandedGeneration = instance.prefab._handle ? instance.prefab._handle->generation : 0;
    return result;
}

std::size_t refreshPrefabInstances(Scene& scene)
{
    auto& registry = scene.getRegistry();
    std::vector<entt::entity> stale;
    for (const auto entity : registry.view<PrefabInstanceComponent>()) {
        auto& instance = registry.get<PrefabInstanceComponent>(entity);
        if (!instance.prefab._handle) {
            continue;
        }
        const uint64_t generation = instance.prefab._handle->generation;
        if (generation != instance._expandedGeneration) {
            stale.push_back(entity);
        }
    }

    std::size_t refreshed = 0;
    for (const entt::entity handle : stale) {
        Entity* root = scene.getEntityByEnttID(handle);
        if (root == nullptr) {
            continue;
        }
        auto* instance = root->tryGetComponent<PrefabInstanceComponent>();
        if (instance == nullptr || !instance->prefab._handle) {
            continue;
        }
        const std::shared_ptr<FPrefabDocument> document = instance->prefab.getShared();
        if (!document) {
            continue;
        }
        expandPrefabInstance(scene, *root, *instance, *document);
        ++refreshed;
    }
    return refreshed;
}

nlohmann::json serializePrefabInstanceEntity(Entity& instanceRoot, PrefabInstanceComponent& instance)
{
    nlohmann::json json = nlohmann::json::object();
    if (const auto* id = instanceRoot.tryGetComponent<IDComponent>()) {
        json["id"] = id->_id.value;
    }
    json["name"] = instanceRoot.name;
    json["prefab"] = serializeAssetRefJson(instance.prefab);

    const std::string rootNodeId = rootNodeIdOf(instanceRoot);
    if (!rootNodeId.empty()) {
        const auto transformType = ECSRegistry::get().getTypeIndex(FName("TransformComponent"));
        void*      transform     = transformType
                                       ? ECSRegistry::get().getComponent(*transformType, *instanceRoot.getRegistry(),
                                                                         instanceRoot.getHandle())
                                       : nullptr;
        if (transform != nullptr) {
            // Untrimmed: contract 4.8 requires the root transform's position,
            // rotation and scale to be present even when they equal defaults.
            const nlohmann::json rootTransform =
                ReflectionSerializer::serializeByRuntimeReflection(transform, *transformType, "TransformComponent");
            for (const char* field : {"_position", "_rotation", "_scale"}) {
                if (!instance.hasOverride(rootNodeId, "TransformComponent", field) &&
                    rootTransform.contains(field)) {
                    instance.setOverride(rootNodeId, "TransformComponent", field, rootTransform[field]);
                }
            }
        }
    }

    if (!instance.overrides.empty()) {
        json["overrides"] = instance.overrides;
    }
    if (!instance.addedComponents.empty()) {
        json["addedComponents"] = instance.addedComponents;
    }
    if (!instance.removedNodes.empty()) {
        json["removedNodes"] = instance.removedNodes;
    }

    Node* rootNode = instanceRoot.getScene() ? instanceRoot.getScene()->getNodeByEntity(&instanceRoot) : nullptr;
    if (rootNode != nullptr) {
        SceneSerializer serializer(instanceRoot.getScene());
        const auto* id = instanceRoot.tryGetComponent<IDComponent>();
        nlohmann::json children =
            serializeChildren(serializer, *rootNode, id ? id->_id.value : 0, rootNodeId);
        if (!children.empty()) {
            json["children"] = std::move(children);
        }
    }
    return json;
}

bool deserializePrefabInstanceFields(const nlohmann::json& json, PrefabInstanceComponent& instance, std::string& error)
{
    const auto prefab = json.find("prefab");
    if (prefab == json.end() || !prefab->is_object()) {
        error = "prefab must be an object";
        return false;
    }
    try {
        deserializeAssetRefJson(instance.prefab, *prefab);
    }
    catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }

    instance.overrides.clear();
    if (const auto overrides = json.find("overrides"); overrides != json.end() && overrides->is_object()) {
        instance.overrides = *overrides;
    }
    instance.addedComponents.clear();
    if (const auto added = json.find("addedComponents"); added != json.end() && added->is_object()) {
        instance.addedComponents = *added;
    }
    instance.removedNodes.clear();
    if (const auto removed = json.find("removedNodes"); removed != json.end() && removed->is_array()) {
        for (const auto& node : *removed) {
            if (node.is_string()) {
                instance.removedNodes.push_back(node.get<std::string>());
            }
        }
    }
    error.clear();
    return true;
}

bool deserializePrefabInstanceChildren(Scene& scene, Entity& instanceRoot, const nlohmann::json& children,
                                          const FPrefabDocument& document, std::string& error)
{
    if (children.is_null() || (children.is_array() && children.empty())) {
        return true;
    }
    if (!children.is_array()) {
        error = "instance children must be an array";
        return false;
    }

    Node* rootNode = scene.getNodeByEntity(&instanceRoot);
    if (rootNode == nullptr) {
        error = "instance root has no node";
        return false;
    }

    const uint64_t rootId = instanceRoot.getComponent<IDComponent>()->_id.value;
    const auto findNode = [&](std::string_view nodeId) -> Node* {
        if (nodeId.empty()) {
            return rootNode;
        }
        std::vector<Node*> stack{rootNode};
        while (!stack.empty()) {
            Node* node = stack.back();
            stack.pop_back();
            if (Entity* entity = node->getEntity()) {
                if (const auto* marker = entity->tryGetComponent<PrefabNodeComponent>();
                    marker && marker->instanceRoot == rootId && marker->nodeId == nodeId) {
                    return node;
                }
            }
            for (Node* child : node->getChildren()) {
                stack.push_back(child);
            }
        }
        return nullptr;
    };

    SceneSerializer serializer(&scene);
    const std::function<bool(const nlohmann::json&, Node*)> createChildren =
        [&](const nlohmann::json& entries, Node* fallbackParent) -> bool {
        if (!entries.is_array()) {
            error = "instance children must be an array";
            return false;
        }
        for (const auto& entry : entries) {
            if (!entry.is_object()) {
                error = "instance child must be an object";
                return false;
            }
            const std::string name = entry.value("name", std::string("Entity"));
            const uint64_t id = entry.value("id", 0ull);
            nlohmann::json entityJson = nlohmann::json::object();
            entityJson["id"] = id;
            entityJson["name"] = name;
            entityJson["components"] = entry.value("components", nlohmann::json::object());
            Entity* entity = serializer.deserializeEntity(entityJson);
            if (entity == nullptr) {
                error = "cannot create instance child '" + name + "'";
                return false;
            }
            const std::string parentNodeId = entry.value("parentNode", std::string());
            Node* parentNode = findNode(parentNodeId);
            if (parentNode == nullptr) {
                parentNode = fallbackParent;
            }
            Node* node = scene.createNode3D(name, parentNode, entity);
            if (node == nullptr) {
                error = "cannot create node for instance child '" + name + "'";
                return false;
            }
            if (entry.contains("children")) {
                if (!createChildren(entry["children"], node)) {
                    return false;
                }
            }
        }
        return true;
    };

    (void)document;
    return createChildren(children, rootNode);
}

} // namespace ya

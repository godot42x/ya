#include "Scene/Serialization/PrefabDocument.h"

#include "Core/Common/AssetDocumentManager.h"
#include "Core/Common/AssetReferenceWalk.h"
#include "Core/Common/JsonDocument.h"
#include "Core/Reflection/DeferredInitializer.h"
#include "Core/Log.h"
#include "Core/TypeIndex.h"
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

constexpr std::string_view kPrefabType = "prefab";
constexpr uint32_t         kPrefabVersion = 1;

bool readHeader(const nlohmann::json& json, AssetDocumentHeader& header, std::string& error)
{
    if (!json.is_object()) {
        error = "the document is not a JSON object";
        return false;
    }
    const auto type = json.find("type");
    if (type == json.end() || !type->is_string() || type->get<std::string>() != kPrefabType) {
        error = "type must be \"prefab\"";
        return false;
    }
    const auto version = json.find("version");
    if (version == json.end() || !version->is_number_unsigned() || version->get<uint32_t>() != kPrefabVersion) {
        error = "version must be 1";
        return false;
    }
    const auto uuid = json.find("uuid");
    if (uuid == json.end() || !uuid->is_string()) {
        error = "uuid must be a canonical asset id string";
        return false;
    }
    if (!AssetId::parse(uuid->get<std::string>(), header.uuid, error)) {
        return false;
    }
    header.type    = kPrefabType;
    header.version = kPrefabVersion;
    return true;
}

bool componentMapHasInstance(const nlohmann::json& components, std::string& error)
{
    if (!components.is_object()) {
        error = "components must be an object";
        return true;
    }
    for (auto it = components.begin(); it != components.end(); ++it) {
        if (it.key() == "PrefabInstanceComponent" || it.key() == "PrefabNodeComponent") {
            error = "v1 prefab documents cannot contain prefab instances ('" + it.key() + "')";
            return true;
        }
        if (it->is_object() && it->contains("prefab")) {
            error = "v1 prefab documents cannot contain nested prefab fields";
            return true;
        }
    }
    return false;
}

void collectUniqueId(std::string& id, std::unordered_map<std::string, int>& used)
{
    int& count = used[id];
    ++count;
    if (count > 1) {
        const std::string base = id;
        id = base + "#" + std::to_string(count);
    }
}

std::string childPath(const std::string& parent, const std::string& name)
{
    return parent.empty() ? name : parent + "/" + name;
}

} // namespace

const FPrefabNode* FPrefabDocument::findNode(std::string_view nodeId) const
{
    for (const FPrefabNode& node : nodes) {
        if (node.id == nodeId) {
            return &node;
        }
    }
    return nullptr;
}

std::shared_ptr<FPrefabDocument> PrefabDocumentTraits::parse(const std::string& text, std::string& error)
{
    error.clear();
    nlohmann::json json;
    if (!parseJsonDocument(text, json, error)) {
        return nullptr;
    }
    auto document = std::make_shared<FPrefabDocument>();
    if (!parsePrefabDocumentJson(json, *document, error)) {
        return nullptr;
    }
    return document;
}

void PrefabDocumentTraits::logCannotRead(const std::string& path)
{
    YA_CORE_ERROR("PrefabDocument: cannot read '{}'", path);
}

void PrefabDocumentTraits::logInvalid(const std::string& path, const std::string& error)
{
    YA_CORE_ERROR("PrefabDocument: '{}' is not a valid prefab: {}", path, error);
}

nlohmann::json serializePrefabDocumentJson(const FPrefabDocument& document)
{
    nlohmann::json json = nlohmann::json::object();
    applyAssetDocumentHeader(json, kPrefabType, kPrefabVersion, document.header.uuid);
    json["root"] = document.root;
    json["nodes"] = nlohmann::json::array();
    for (const FPrefabNode& node : document.nodes) {
        nlohmann::json nodeJson = nlohmann::json::object();
        nodeJson["id"] = node.id;
        nodeJson["name"] = node.name;
        nodeJson["parent"] = node.parent.empty() ? nlohmann::json(nullptr) : nlohmann::json(node.parent);
        nodeJson["components"] = node.components.is_object() ? node.components : nlohmann::json::object();
        json["nodes"].push_back(std::move(nodeJson));
    }
    return json;
}

bool parsePrefabDocumentJson(const nlohmann::json& json, FPrefabDocument& out, std::string& error)
{
    FPrefabDocument document;
    if (!readHeader(json, document.header, error)) {
        return false;
    }

    const auto root = json.find("root");
    if (root == json.end() || !root->is_string() || root->get<std::string>().empty()) {
        error = "root must name the root node";
        return false;
    }
    document.root = root->get<std::string>();

    const auto nodes = json.find("nodes");
    if (nodes == json.end() || !nodes->is_array() || nodes->empty()) {
        error = "nodes must be a non-empty array";
        return false;
    }

    std::unordered_map<std::string, int> usedIds;
    std::unordered_map<std::string, const nlohmann::json*> byId;
    for (std::size_t index = 0; index < nodes->size(); ++index) {
        const nlohmann::json& nodeJson = (*nodes)[index];
        const std::string origin = "nodes[" + std::to_string(index) + "]";
        if (!nodeJson.is_object()) {
            error = origin + " must be an object";
            return false;
        }
        if (nodeJson.contains("prefab") || nodeJson.contains("instances")) {
            error = origin + " cannot contain a nested prefab instance";
            return false;
        }
        const auto id = nodeJson.find("id");
        if (id == nodeJson.end() || !id->is_string() || id->get<std::string>().empty()) {
            error = origin + ".id must be a non-empty string";
            return false;
        }
        FPrefabNode node;
        node.id = id->get<std::string>();
        if (byId.contains(node.id)) {
            error = "duplicate node id '" + node.id + "'";
            return false;
        }
        const auto name = nodeJson.find("name");
        if (name == nodeJson.end() || !name->is_string()) {
            error = origin + ".name must be a string";
            return false;
        }
        node.name = name->get<std::string>();
        const auto parent = nodeJson.find("parent");
        if (parent != nodeJson.end() && !parent->is_null()) {
            if (!parent->is_string()) {
                error = origin + ".parent must be a string or null";
                return false;
            }
            node.parent = parent->get<std::string>();
        }
        const auto components = nodeJson.find("components");
        if (components != nodeJson.end()) {
            if (!components->is_object()) {
                error = origin + ".components must be an object";
                return false;
            }
            node.components = *components;
        }
        std::string nestedError;
        if (componentMapHasInstance(node.components, nestedError)) {
            error = origin + ": " + nestedError;
            return false;
        }
        byId.emplace(node.id, &nodeJson);
        collectUniqueId(node.id, usedIds);
        document.nodes.push_back(std::move(node));
    }

    if (!byId.contains(document.root)) {
        error = "root node '" + document.root + "' is not present in nodes";
        return false;
    }
    for (const FPrefabNode& node : document.nodes) {
        if (node.id == document.root) {
            if (!node.parent.empty()) {
                error = "root node must not have a parent";
                return false;
            }
            continue;
        }
        if (node.parent.empty() || !byId.contains(node.parent)) {
            error = "node '" + node.id + "' has an unknown parent '" + node.parent + "'";
            return false;
        }
    }

    // Parent chain cycle check.
    std::unordered_map<std::string, std::string> parents;
    for (const FPrefabNode& node : document.nodes) {
        parents.emplace(node.id, node.parent);
    }
    for (const FPrefabNode& node : document.nodes) {
        std::unordered_set<std::string> seen;
        std::string current = node.id;
        while (!current.empty() && current != document.root) {
            if (!seen.insert(current).second) {
                error = "node parent chain contains a cycle at '" + current + "'";
                return false;
            }
            current = parents[current];
        }
    }

    out = std::move(document);
    error.clear();
    return true;
}

bool capturePrefabDocument(Scene& scene, Node* rootNode, FPrefabDocument& out, std::string& error)
{
    if (rootNode == nullptr || rootNode->getEntity() == nullptr) {
        error = "prefab root node must have an entity";
        return false;
    }
    FPrefabDocument document;
    document.header.type = std::string(kPrefabType);
    document.header.version = kPrefabVersion;
    document.header.uuid = AssetId::generate();
    document.root = rootNode->getName();

    SceneSerializer serializer(&scene);
    std::unordered_map<std::string, int> usedIds;

    const auto captureNode = [&](const auto& self, Node* node, const std::string& parentId) -> bool {
        Entity* entity = node->getEntity();
        if (entity == nullptr) {
            error = "prefab node '" + node->getName() + "' has no entity";
            return false;
        }
        FPrefabNode prefabNode;
        prefabNode.id = childPath(parentId, node->getName());
        collectUniqueId(prefabNode.id, usedIds);
        prefabNode.name = node->getName();
        prefabNode.parent = parentId;
        prefabNode.components = serializer.serializeComponents(entity);
        prefabNode.components.erase("PrefabNodeComponent");
        prefabNode.components.erase("PrefabInstanceComponent");
        const std::string currentId = prefabNode.id;
        document.nodes.push_back(std::move(prefabNode));
        for (Node* child : node->getChildren()) {
            if (!self(self, child, currentId)) {
                return false;
            }
        }
        return true;
    };

    if (!captureNode(captureNode, rootNode, {})) {
        return false;
    }
    out = std::move(document);
    error.clear();
    return true;
}

namespace
{

AssetDependencyProducerResult producePrefabDocumentReferences(const AssetDependencyProducerInput& input)
{
    AssetDependencyProducerResult result;
    nlohmann::json json;
    std::string error;
    if (!parseJsonDocument(input.source, json, error)) {
        result.issues.push_back({EAssetDeclarationIssue::MalformedDocument, {}, "not valid JSON: " + error});
        return result;
    }
    FPrefabDocument document;
    if (!parsePrefabDocumentJson(json, document, error)) {
        result.issues.push_back({EAssetDeclarationIssue::MalformedDocument, {}, error});
        return result;
    }
    for (const FPrefabNode& node : document.nodes) {
        for (auto it = node.components.begin(); it != node.components.end(); ++it) {
            if (it.key() == "LuaScriptComponent") {
                continue;
            }
            const std::string origin = "nodes[" + node.id + "].components." + it.key();
            AssetReferenceWalkResult walk =
                walkReflectedAssetReferences(*it, it.key(), origin);
            std::move(walk.references.begin(), walk.references.end(), std::back_inserter(result.edges));
            std::move(walk.issues.begin(), walk.issues.end(), std::back_inserter(result.issues));
        }
    }
    return result;
}

struct FPrefabDocumentRegistration
{
    FPrefabDocumentRegistration()
    {
        reflection::deferStaticInit([] {
            AssetTypeRegistry::registerDocument<FPrefabDocument, PrefabDocumentTraits, PrefabAssetRef>(1);
            if (!hasAssetDependencyProducer(".prefab.json")) {
                registerAssetDependencyProducer(".prefab.json", &producePrefabDocumentReferences);
            }
        });
    }
};

const FPrefabDocumentRegistration g_prefabDocumentRegistration;

} // namespace

} // namespace ya

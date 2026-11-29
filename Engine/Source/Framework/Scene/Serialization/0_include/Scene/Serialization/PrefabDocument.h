#pragma once

#include "Core/Api.h"
#include "Core/Common/AssetDocumentHeader.h"
#include "Core/Common/AssetId.h"
#include "Core/Common/AssetRef.h"

#include <nlohmann/json.hpp>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ya
{

struct Scene;
struct Entity;
struct Node;

/// One authored node in a prefab document. `components` is the exact JSON
/// produced by SceneSerializer's per-component reflection entry; a prefab does
/// not own a second component codec.
struct FPrefabNode
{
    std::string      id;
    std::string      name;
    std::string      parent;
    nlohmann::json   components = nlohmann::json::object();
};

struct YA_SCENE_SERIALIZATION_API FPrefabDocument
{
    AssetDocumentHeader  header;
    std::string          root;
    std::vector<FPrefabNode> nodes;

    [[nodiscard]] const FPrefabNode* findNode(std::string_view nodeId) const;
};

struct YA_SCENE_SERIALIZATION_API PrefabAssetRef : public AssetRef<FPrefabDocument>
{
    YA_REFLECT_BEGIN(PrefabAssetRef, AssetRefBase)
    YA_REFLECT_END()
    YA_REFLECT_COPIES_AS_VALUE()

    PrefabAssetRef() = default;
    explicit PrefabAssetRef(const std::string& path) : AssetRef<FPrefabDocument>(path) { rebind(); }

    [[nodiscard]] AssetTypeDesc assetTypeDesc() const override
    {
        return AssetTypeDesc{
            .name         = "prefab",
            .displayName  = "Select Prefab",
            .extensions   = {".prefab.json"},
            .refType      = type_index_v<PrefabAssetRef>,
            .resourceType = type_index_v<FPrefabDocument>,
        };
    }
};

struct YA_SCENE_SERIALIZATION_API PrefabDocumentTraits
{
    static std::shared_ptr<FPrefabDocument> parse(const std::string& text, std::string& error);
    static void logCannotRead(const std::string& path);
    static void logInvalid(const std::string& path, const std::string& error);
};

[[nodiscard]] YA_SCENE_SERIALIZATION_API nlohmann::json serializePrefabDocumentJson(const FPrefabDocument& document);
[[nodiscard]] YA_SCENE_SERIALIZATION_API bool parsePrefabDocumentJson(const nlohmann::json& json,
                                                                       FPrefabDocument& out, std::string& error);

/// Builds a prefab document from one live scene subtree. Components come from
/// SceneSerializer::serializeComponents, the same path used by .scene.json.
[[nodiscard]] YA_SCENE_SERIALIZATION_API bool capturePrefabDocument(Scene& scene, Node* rootNode,
                                                                   FPrefabDocument& out, std::string& error);

} // namespace ya

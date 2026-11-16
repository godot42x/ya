#pragma once

#include "Core/Api.h"
#include "ECS/Component.h"
#include "Scene/Serialization/PrefabDocument.h"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ya
{

struct Scene;
struct Entity;
struct Node;

/// Runtime-only provenance for one entity expanded from a prefab. Never
/// serialized: scene save writes the instance declaration, not the expansion.
struct PrefabNodeComponent : public IComponent
{
    YA_REFLECT_BEGIN(PrefabNodeComponent)
    YA_REFLECT_END()

    uint64_t    instanceRoot = 0;
    std::string nodeId;
};

/// One override value keyed by the explicit (node, component, top-level field)
/// tuple. The key's existence is the override; values are never inferred by
/// diffing against the prefab default.
using PrefabOverrideFields = std::map<std::string, std::map<std::string, std::map<std::string, nlohmann::json>>>;

struct YA_SCENE_SERIALIZATION_API PrefabInstanceComponent : public IComponent
{
    YA_REFLECT_BEGIN(PrefabInstanceComponent)
    YA_REFLECT_END()

    PrefabAssetRef       prefab;
    PrefabOverrideFields overrides;
    std::map<std::string, std::map<std::string, nlohmann::json>> addedComponents;
    std::vector<std::string> removedNodes;
    /// Transient load payload: external children declared on the instance
    /// entry. Never serialized back from this field; SceneSerializer owns it.
    nlohmann::json pendingChildren = nlohmann::json::array();
    /// Runtime-only: asset slot generation seen at the last expansion. Hot
    /// reload compares it with the live slot and re-expands on change.
    uint64_t _expandedGeneration = 0;

    [[nodiscard]] bool hasOverride(std::string_view nodeId, std::string_view componentName,
                                   std::string_view fieldName) const;
    [[nodiscard]] const nlohmann::json* findOverride(std::string_view nodeId, std::string_view componentName,
                                                      std::string_view fieldName) const;
    void setOverride(std::string nodeId, std::string componentName, std::string fieldName, nlohmann::json value);
    bool revertOverride(std::string_view nodeId, std::string_view componentName, std::string_view fieldName);

    [[nodiscard]] std::vector<std::string> unresolvedOverrides(const FPrefabDocument& document) const;
};

struct FPrefabExpansionResult
{
    Entity*                  root = nullptr;
    std::vector<Entity*>     entities;
    std::vector<std::string> unresolvedOverrides;
};

/// Expands / re-expands one instance in place. Existing entities are reused by
/// node id, so external children and non-prefab runtime state survive. Applies
/// base components, addedComponents, overrides and removedNodes in that order.
[[nodiscard]] YA_SCENE_SERIALIZATION_API FPrefabExpansionResult
expandPrefabInstance(Scene& scene, Entity& instanceRoot, PrefabInstanceComponent& instance,
                     const FPrefabDocument& document);

/// Re-expands every loaded instance whose prefab document generation changed.
/// Call from scene update / editor tick; returns the number re-expanded.
[[nodiscard]] YA_SCENE_SERIALIZATION_API std::size_t refreshPrefabInstances(Scene& scene);

/// Scene-level persistence helpers shared with SceneSerializer. The serializer
/// writes/reads the instance entry shape; these keep the exact `{id, name,
/// prefab, overrides, addedComponents, removedNodes, children}` contract in one
/// place.
[[nodiscard]] YA_SCENE_SERIALIZATION_API nlohmann::json
serializePrefabInstanceEntity(Entity& instanceRoot, PrefabInstanceComponent& instance);
[[nodiscard]] YA_SCENE_SERIALIZATION_API bool
deserializePrefabInstanceFields(const nlohmann::json& json, PrefabInstanceComponent& instance, std::string& error);

/// Creates the authored (non-prefab) children declared on an instance entry,
/// attaching each under the expanded node named by parentNode.
[[nodiscard]] YA_SCENE_SERIALIZATION_API bool
deserializePrefabInstanceChildren(Scene& scene, Entity& instanceRoot, const nlohmann::json& children,
                                  const FPrefabDocument& document, std::string& error);

} // namespace ya

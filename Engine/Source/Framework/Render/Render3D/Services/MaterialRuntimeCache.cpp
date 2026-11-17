#include "Render3D/Services/MaterialRuntimeCache.h"

#include "Core/Common/DeferredDeletionQueue.h"
#include "Core/Log.h"
#include "Core/Reflection/ReflectionSerializer.h"
#include "ECS/Component/Mesh/MeshRendererComponent.h"
#include "ECS/Component/Mesh/SkinnedMeshRendererComponent.h"
#include "Render3D/Material/MaterialFamilies.h"
#include "Render3D/Material/MaterialFactory.h"
#include "Resource/Core/Material/MaterialDocument.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ya
{

namespace
{

struct FSharedMaterialEntry
{
    Material*   material = nullptr;
    std::string key;
};

/// One entry per material asset UUID. Every entity referencing the same
/// document shares this Material* (and therefore its materialIndex), while a
/// document edit or async texture completion updates that instance once in place.
std::unordered_map<std::string, FSharedMaterialEntry>& sharedAssetMaterials()
{
    static std::unordered_map<std::string, FSharedMaterialEntry> materials;
    return materials;
}

/// Appends the live resolve state of every reflected AssetRefBase inside obj
/// so async texture completion invalidates the material key and triggers a
/// single descriptor rebind when ready.
void appendReflectedAssetRefStates(const void* obj, type_index_t typeIndex, std::string& outKey)
{
    if (obj == nullptr) {
        return;
    }
    ClassRegistry& registry = ClassRegistry::instance();
    if (registry.isDerivedFrom(typeIndex, type_index_v<AssetRefBase>)) {
        const auto& ref = *static_cast<const AssetRefBase*>(obj);
        outKey += '#';
        outKey += std::to_string(static_cast<int>(ref.getResolveState()));
        return;
    }
    const Class* cls = registry.getClass(typeIndex);
    if (cls == nullptr) {
        return;
    }
    for (const auto parentTypeId : cls->parents) {
        const void* parentObj = cls->getParentPointer(const_cast<void*>(obj), parentTypeId);
        if (parentObj != nullptr) {
            appendReflectedAssetRefStates(parentObj, parentTypeId, outKey);
        }
    }
    cls->visitOwnProperties([&](const std::string&, const Property& prop) {
        const void* fieldPtr = prop.getAddress(obj);
        if (fieldPtr != nullptr) {
            appendReflectedAssetRefStates(fieldPtr, prop.typeIndex, outKey);
        }
    });
}

struct FMaterialResolveContext
{
    AssetHandle<FMaterialDocument> parent;
};

/// Terrain owns exactly one material slot and no component-side runtime state
/// (ya-ecs-systems cannot depend on ya-render-3d), so its private Material* is
/// held here, keyed by scene + entity and released when the component or scene
/// goes away.
struct FTerrainStateKey
{
    Scene*   scene  = nullptr;
    uint32_t entity = 0;
    bool     operator<(const FTerrainStateKey& other) const
    {
        if (scene != other.scene) return scene < other.scene;
        return entity < other.entity;
    }
};

std::map<FTerrainStateKey, FMaterialSlotRuntimeState>& terrainStates()
{
    static std::map<FTerrainStateKey, FMaterialSlotRuntimeState> states;
    return states;
}

const FMaterialDocument* resolveParent(FMaterialResolveContext& context, const AssetId& id)
{
    MaterialAssetRef ref;
    ref.setAssetId(id, {});
    const FMaterialDocument* document = ref.get();
    if (document != nullptr) {
        context.parent = ref._handle;
    }
    return document;
}

Material* encode(const std::string& family, const FComposedMaterialParams& effective,
                 const std::string& label, std::string& error)
{
    const FnMaterialFamilyEncoder* encoder = FMaterialFamilyEncoderRegistry::instance().find(family);
    if (encoder == nullptr || !*encoder) {
        error = "no runtime encoder for material family '" + family + "'";
        return nullptr;
    }
    Material* material = (*encoder)(effective.get(), label);
    if (material == nullptr) {
        error = "material encoder failed for family '" + family + "'";
    }
    return material;
}

bool updateExisting(const std::string& family, const FComposedMaterialParams& effective,
                    Material* material)
{
    if (material == nullptr) {
        return false;
    }
    const FnMaterialFamilyUpdater* updater = FMaterialFamilyEncoderRegistry::instance().findUpdater(family);
    return updater != nullptr && *updater && (*updater)(effective.get(), material);
}

bool composeOnly(const FMaterialSlot& slot, FMaterialResolveContext& context,
                 FComposedMaterialParams& effective, std::string& key, std::string& family,
                 std::string& error)
{
    const FInPlaceMaterial* material = nullptr;
    if (slot.hasAsset()) {
        MaterialAssetRef ref = slot.asset;
        const FMaterialDocument* document = ref.get();
        if (document == nullptr) {
            error = "material '" + slot.asset.getHint() + "' is not loaded";
            return false;
        }
        context.parent = ref._handle;
        material        = &document->material;
        key             = "asset:" + slot.asset.getAssetId().toString() + ":";
    }
    else {
        material = &slot.inPlace;
        key      = "inline:";
    }
    const FnResolveMaterialDocument lookup = [&context](const AssetId& id) {
        return resolveParent(context, id);
    };
    if (!composeMaterialEffectiveParams(*material, lookup, effective, error)) {
        return false;
    }
    family = material->family;
    key += ReflectionSerializer::serializeByRuntimeReflection(effective.get(), effective.paramsType).dump();
    appendReflectedAssetRefStates(effective.get(), effective.paramsType, key);
    return true;
}

void retireIfPrivate(Material* material, bool bShared)
{
    if (material != nullptr && !bShared) {
        MaterialRuntimeCache::retirePrivate(material);
    }
}

void destroyMaterialNow(Material* material)
{
    if (material == nullptr) {
        return;
    }
    if (auto* factory = MaterialFactory::get()) {
        factory->destroyMaterial(material);
    }
}

} // namespace

void MaterialRuntimeCache::retirePrivate(Material* material)
{
    if (material == nullptr) {
        return;
    }
    auto& queue = DeferredDeletionQueue::get();
    if (queue.isInitialized()) {
        queue.enqueue(queue.currentFrame(), [material]() { destroyMaterialNow(material); });
        return;
    }
    destroyMaterialNow(material);
}

void MaterialRuntimeCache::clearShared()
{
    auto& materials = sharedAssetMaterials();
    for (auto& [key, entry] : materials) {
        (void)key;
        destroyMaterialNow(entry.material);
    }
    materials.clear();

    for (auto& [key, state] : terrainStates()) {
        (void)key;
        for (std::size_t index = 0; index < state._runtimeMaterials.size(); ++index) {
            const bool bShared =
                index < state._runtimeMaterialShared.size() && state._runtimeMaterialShared[index];
            if (!bShared) {
                destroyMaterialNow(state._runtimeMaterials[index]);
            }
        }
        state.clearRuntimeMaterials();
    }
    terrainStates().clear();
}

static bool bindSlots(FMaterialSlotRuntimeState& state, const std::vector<FMaterialSlot>& slots,
                      const std::string& kind);

bool MaterialRuntimeCache::bind(MeshRendererComponent& renderer)
{
    return bindSlots(renderer, renderer.materials, "MeshRenderer");
}

bool MaterialRuntimeCache::bind(SkinnedMeshRendererComponent& renderer)
{
    return bindSlots(renderer, renderer.materials, "SkinnedMeshRenderer");
}

static bool bindSlots(FMaterialSlotRuntimeState& state, const std::vector<FMaterialSlot>& slots, const std::string& kind)
{
    if (slots.empty()) {
        state.clearRuntimeMaterials();
        return true;
    }

    const size_t previousCount = state._runtimeMaterials.size();
    std::vector<std::string> keys;
    std::vector<std::string> families;
    std::vector<Material*>   materials;
    std::vector<bool>        shared;
    keys.reserve(slots.size());
    families.reserve(slots.size());
    materials.reserve(slots.size());
    shared.reserve(slots.size());

    bool complete = true;
    for (std::size_t index = 0; index < slots.size(); ++index) {
        const FMaterialSlot& slot = slots[index];
        if (slot.isEmpty()) {
            keys.push_back({});
            families.push_back({});
            materials.push_back(nullptr);
            shared.push_back(false);
            if (index < previousCount) {
                retireIfPrivate(state._runtimeMaterials[index],
                                index < state._runtimeMaterialShared.size() &&
                                    state._runtimeMaterialShared[index]);
            }
            continue;
        }

        FMaterialResolveContext context;
        FComposedMaterialParams effective;
        std::string key;
        std::string family;
        std::string error;
        if (!composeOnly(slot, context, effective, key, family, error)) {
            YA_CORE_ERROR("{}: material slot {} cannot resolve: {}", kind, index, error);
            keys.push_back({});
            families.push_back({});
            materials.push_back(nullptr);
            shared.push_back(false);
            if (index < previousCount) {
                retireIfPrivate(state._runtimeMaterials[index],
                                index < state._runtimeMaterialShared.size() &&
                                    state._runtimeMaterialShared[index]);
            }
            complete = false;
            continue;
        }

        Material* previous = index < previousCount ? state._runtimeMaterials[index] : nullptr;
        const bool previousShared =
            index < state._runtimeMaterialShared.size() && state._runtimeMaterialShared[index];
        const std::string previousFamily = index < state._runtimeMaterialFamilies.size()
                                               ? state._runtimeMaterialFamilies[index]
                                               : std::string{};
        const std::string previousKey = index < state._runtimeMaterialKeys.size()
                                            ? state._runtimeMaterialKeys[index]
                                            : std::string{};
        const bool sameFamily = previousFamily == family;
        const bool sameKey    = previousKey == key;

        Material* material = nullptr;
        if (slot.hasAsset()) {
            auto& sharedMap = sharedAssetMaterials();
            const std::string assetKey = "asset:" + slot.asset.getAssetId().toString();
            const auto it = sharedMap.find(assetKey);
            if (it != sharedMap.end() && it->second.key == key) {
                material = it->second.material;
            }
            else if (it != sharedMap.end() && updateExisting(family, effective, it->second.material)) {
                it->second.key = key;
                material       = it->second.material;
            }
            else {
                const std::string label = "SharedMaterial#" + slot.asset.getAssetId().toString();
                material = encode(family, effective, label, error);
                if (material != nullptr) {
                    if (it != sharedMap.end()) {
                        MaterialRuntimeCache::retirePrivate(it->second.material);
                    }
                    sharedMap[assetKey] = FSharedMaterialEntry{.material = material, .key = key};
                }
                else {
                    complete = false;
                    YA_CORE_ERROR("{}: material slot {} cannot encode: {}", kind, index, error);
                }
            }
        }
        else if (previous != nullptr && !previousShared && sameFamily) {
            material = previous;
            if (!sameKey && !updateExisting(family, effective, material)) {
                material = encode(family, effective,
                                  std::string(kind) + "#" +
                                      std::to_string(reinterpret_cast<uintptr_t>(&state)) + "_" +
                                      std::to_string(index),
                                  error);
                if (material == nullptr) {
                    complete = false;
                    YA_CORE_ERROR("{}: material slot {} cannot encode: {}", kind, index, error);
                }
            }
        }
        else {
            material = encode(family, effective,
                              std::string(kind) + "#" + std::to_string(reinterpret_cast<uintptr_t>(&state)) + "_" +
                                  std::to_string(index),
                              error);
            if (material == nullptr) {
                complete = false;
                YA_CORE_ERROR("{}: material slot {} cannot encode: {}", kind, index, error);
            }
        }

        bool keptPrevious = false;
        if (material == nullptr && previous != nullptr) {
            // A failed encode must not throw away the last good instance. Keep
            // its bind state so the next extraction can retry the edit.
            material      = previous;
            key           = previousKey;
            family        = previousFamily;
            keptPrevious  = true;
        }
        if (previous != nullptr && previous != material) {
            retireIfPrivate(previous, previousShared);
        }
        keys.push_back(std::move(key));
        families.push_back(std::move(family));
        materials.push_back(material);
        shared.push_back(keptPrevious ? previousShared : slot.hasAsset());
    }

    // Slots removed since the previous bind release their private instance.
    for (std::size_t index = slots.size(); index < previousCount; ++index) {
        retireIfPrivate(state._runtimeMaterials[index],
                        index < state._runtimeMaterialShared.size() &&
                            state._runtimeMaterialShared[index]);
    }

    state._runtimeMaterialKeys        = std::move(keys);
    state._runtimeMaterialFamilies    = std::move(families);
    state._runtimeMaterials           = std::move(materials);
    state._runtimeMaterialShared      = std::move(shared);
    return complete;
}

Material* MaterialRuntimeCache::bindTerrain(Scene& scene, entt::entity entity, const FMaterialSlot& slot,
                                            std::string& outFamily)
{
    FMaterialSlotRuntimeState& state = terrainStates()[FTerrainStateKey{&scene, static_cast<uint32_t>(entity)}];
    const std::vector<FMaterialSlot> slots{slot};
    bindSlots(state, slots, "Terrain");
    outFamily = state._runtimeMaterialFamilies.empty() ? std::string{} : state._runtimeMaterialFamilies.front();
    return state._runtimeMaterials.empty() ? nullptr : state._runtimeMaterials.front();
}

void MaterialRuntimeCache::releaseTerrain(Scene& scene, entt::entity entity)
{
    auto& states = terrainStates();
    const auto it = states.find(FTerrainStateKey{&scene, static_cast<uint32_t>(entity)});
    if (it == states.end()) {
        return;
    }
    FMaterialSlotRuntimeState& state = it->second;
    for (std::size_t index = 0; index < state._runtimeMaterials.size(); ++index) {
        const bool bShared = index < state._runtimeMaterialShared.size() && state._runtimeMaterialShared[index];
        retireIfPrivate(state._runtimeMaterials[index], bShared);
    }
    states.erase(it);
}

void MaterialRuntimeCache::releaseSceneTerrains(Scene& scene)
{
    auto& states = terrainStates();
    for (auto it = states.begin(); it != states.end();) {
        if (it->first.scene != &scene) {
            ++it;
            continue;
        }
        FMaterialSlotRuntimeState& state = it->second;
        for (std::size_t index = 0; index < state._runtimeMaterials.size(); ++index) {
            const bool bShared =
                index < state._runtimeMaterialShared.size() && state._runtimeMaterialShared[index];
            retireIfPrivate(state._runtimeMaterials[index], bShared);
        }
        it = states.erase(it);
    }
}

} // namespace ya

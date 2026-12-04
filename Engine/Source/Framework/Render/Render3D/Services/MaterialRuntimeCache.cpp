#include "Render3D/Services/MaterialRuntimeCache.h"

#include "Core/Common/DeferredDeletionQueue.h"
#include "Core/Log.h"
#include "ECS/Component/Mesh/MeshRendererComponent.h"
#include "ECS/Component/Mesh/SkinnedMeshRendererComponent.h"
#include "Render3D/Material/MaterialFactory.h"
#include "Resource/Core/Material/MaterialDocument.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <cstring>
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

struct FParamsSnapshot
{
    type_index_t         type = 0;
    std::vector<uint8_t> bytes;

    [[nodiscard]] bool valid() const { return type != 0 && !bytes.empty(); }
};

struct FSharedMaterialEntry
{
    Material*       material = nullptr;
    FParamsSnapshot params;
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
    cls->visitOwnProperties([&](const std::string&, const Property& prop)
                            {
        const void* fieldPtr = prop.getAddress(obj);
        if (fieldPtr != nullptr) {
            appendReflectedAssetRefStates(fieldPtr, prop.typeIndex, outKey);
        } });
}

void appendAssetRefSource(const MaterialAssetRef& ref, std::string& out)
{
    out += ref.getAssetId().toString();
    out += ':';
    out += std::to_string(reinterpret_cast<uintptr_t>(ref._handle.get()));
    out += ':';
    out += std::to_string(ref._handle ? ref._handle->generation : 0);
}

void appendInPlaceSource(const FInPlaceMaterial& material, std::string& out)
{
    out += material.family;
    out += ':';
    out += std::to_string(material.paramsType());
    out += ':';
    out += std::to_string(reinterpret_cast<uintptr_t>(material.paramsData()));
    out += ':';
    out += std::to_string(material.revision());
    out += ':';
    appendAssetRefSource(material.parent, out);
    appendReflectedAssetRefStates(material.paramsData(), material.paramsType(), out);
}

/// Cheap identity of the authored material input. It intentionally avoids
/// serializing the composed params: the runtime cache walks hundreds of slots
/// every frame, and the old JSON key made every frame pay full reflection
/// serialization even when nothing had changed.
std::string sourceKeyForSlot(const FMaterialSlot& slot)
{
    std::string out;
    if (slot.hasAsset()) {
        out = "asset:";
        appendAssetRefSource(slot.asset, out);
        if (const FMaterialDocument* document = slot.asset.get()) {
            out += "|document:";
            appendInPlaceSource(document->material, out);
        }
        if (slot.hasInPlace()) {
            out += "|override:";
            appendInPlaceSource(slot.inPlace, out);
        }
    }
    else {
        out = "inline:";
        appendInPlaceSource(slot.inPlace, out);
    }
    return out;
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
        if (scene != other.scene) {
            return scene < other.scene;
        }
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

Material* instantiate(const std::string& family, const FComposedMaterialParams& effective,
                      const std::string& label, std::string& error)
{
    MaterialFactory* factory = MaterialFactory::get();
    if (factory == nullptr) {
        error = "material factory is not available";
        return nullptr;
    }
    Material* material = factory->createFamilyMaterial(family, label);
    if (material == nullptr) {
        error = "no runtime material family '" + family + "'";
        return nullptr;
    }
    if (!material->applyFamilyParams(effective.get(), effective.paramsType)) {
        factory->destroyMaterial(material);
        error = "material family '" + family + "' rejected its own parameters";
        return nullptr;
    }
    return material;
}

bool applyParams(const FComposedMaterialParams& effective, Material* material)
{
    return material != nullptr && material->applyFamilyParams(effective.get(), effective.paramsType);
}

FParamsSnapshot snapshotParams(const FComposedMaterialParams& effective, const std::string& family,
                               std::string& error)
{
    const FMaterialFamilyDesc* desc = FMaterialFamilyRegistry::instance().find(family);
    if (desc == nullptr || desc->paramsSize == 0 || effective.get() == nullptr ||
        effective.paramsType != desc->paramsType) {
        error = "material family '" + family + "' has no comparable params size";
        return {};
    }
    FParamsSnapshot snapshot;
    snapshot.type = effective.paramsType;
    snapshot.bytes.resize(desc->paramsSize);
    std::memcpy(snapshot.bytes.data(), effective.get(), desc->paramsSize);
    return snapshot;
}

bool sameParams(const FParamsSnapshot& snapshot, const FComposedMaterialParams& effective)
{
    return snapshot.valid() && snapshot.type == effective.paramsType &&
           effective.get() != nullptr && snapshot.bytes.size() > 0 &&
           std::memcmp(snapshot.bytes.data(), effective.get(), snapshot.bytes.size()) == 0;
}

/// Composes one slot. Every slot form is described as one authoring instance:
/// a base (the asset's material document, or the family defaults) plus the
/// fields the slot overrides. The composition call below is the same for an
/// asset slot, a pure inline slot and an inherited override, so no source is
/// dropped by a "which one wins" branch.
bool composeOnly(const FMaterialSlot& slot, FMaterialResolveContext& context,
                 FComposedMaterialParams& effective, std::string& family, std::string& error)
{
    const FInPlaceMaterial* description = &slot.inPlace;
    FInPlaceMaterial        inlineOverAsset;
    if (slot.hasAsset()) {
        MaterialAssetRef         ref      = slot.asset;
        const FMaterialDocument* document = ref.get();
        if (document == nullptr) {
            error = "material '" + slot.asset.getHint() + "' is not loaded";
            return false;
        }
        context.parent = ref._handle;
        description    = &document->material;
        if (slot.hasInPlace()) {
            // Documents reject this pair; an in-memory slot that still has both
            // keeps the inline fields as overrides of the asset instead of
            // silently ignoring them.
            inlineOverAsset        = slot.inPlace;
            inlineOverAsset.parent = slot.asset;
            description            = &inlineOverAsset;
        }
    }
    const FnResolveMaterialDocument lookup = [&context](const AssetId& id)
    {
        return resolveParent(context, id);
    };
    if (!composeMaterialEffectiveParams(*description, lookup, effective, error)) {
        return false;
    }
    family = description->family;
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
        queue.enqueue(queue.currentFrame(), [material]()
                      { destroyMaterialNow(material); });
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

struct FPreviousBinding
{
    Material*       material = nullptr;
    bool            bShared  = false;
    std::string     family;
    FParamsSnapshot params;
    std::string     sourceKey;
};

FPreviousBinding previousBinding(const FMaterialSlotRuntimeState& state, std::size_t index, std::size_t previousCount)
{
    FPreviousBinding previous;
    if (index >= previousCount) {
        return previous;
    }
    previous.material = state._runtimeMaterials[index];
    previous.bShared  = index < state._runtimeMaterialShared.size() && state._runtimeMaterialShared[index];
    if (index < state._runtimeMaterialFamilies.size()) {
        previous.family = state._runtimeMaterialFamilies[index];
    }
    if (index < state._runtimeSourceKeys.size()) {
        previous.sourceKey = state._runtimeSourceKeys[index];
    }
    if (index < state._runtimeParamsTypes.size() && index < state._runtimeParamsBytes.size()) {
        previous.params.type  = state._runtimeParamsTypes[index];
        previous.params.bytes = state._runtimeParamsBytes[index];
    }
    return previous;
}

void retireSlotAt(FMaterialSlotRuntimeState& state, std::size_t index, std::size_t previousCount)
{
    if (index >= previousCount) {
        return;
    }
    retireIfPrivate(state._runtimeMaterials[index],
                    index < state._runtimeMaterialShared.size() && state._runtimeMaterialShared[index]);
}

std::string privateSlotLabel(const FMaterialSlotRuntimeState& state, const std::string& kind, std::size_t index)
{
    return std::string(kind) + "#" + std::to_string(reinterpret_cast<uintptr_t>(&state)) + "_" + std::to_string(index);
}

Material* resolveSharedAssetMaterial(const FMaterialSlot& slot, const FComposedMaterialParams& effective,
                                     const FParamsSnapshot& snapshot, const std::string& family,
                                     std::string& error, bool& bComplete)
{
    auto&             sharedMap = sharedAssetMaterials();
    const std::string assetKey  = "asset:" + slot.asset.getAssetId().toString();
    const auto        it        = sharedMap.find(assetKey);
    if (it != sharedMap.end() && sameParams(it->second.params, effective)) {
        return it->second.material;
    }
    if (it != sharedMap.end() && applyParams(effective, it->second.material)) {
        it->second.params = snapshot;
        return it->second.material;
    }
    const std::string label    = "SharedMaterial#" + slot.asset.getAssetId().toString();
    Material*         material = instantiate(family, effective, label, error);
    if (material == nullptr) {
        bComplete = false;
        return nullptr;
    }
    if (it != sharedMap.end()) {
        MaterialRuntimeCache::retirePrivate(it->second.material);
    }
    sharedMap[assetKey] = FSharedMaterialEntry{.material = material, .params = snapshot};
    return material;
}

/// Picks the material for one slot: the shared asset instance, the previous
/// private instance when the family still matches, or a new private instance.
Material* selectSlotMaterial(const FMaterialSlot& slot, const FMaterialSlotRuntimeState& state, std::size_t index,
                             const FPreviousBinding& previous, bool bSameFamily, bool bSameParams,
                             const FComposedMaterialParams& effective, const FParamsSnapshot& snapshot,
                             const std::string& family, const std::string& kind, std::string& error,
                             bool& bComplete)
{
    // A slot that overrides its asset inline is per-slot state, so it cannot
    // use the instance shared by every user of that asset.
    if (slot.hasAsset() && !slot.hasInPlace()) {
        Material* material = resolveSharedAssetMaterial(slot, effective, snapshot, family, error, bComplete);
        if (material == nullptr) {
            YA_CORE_ERROR("{}: material slot {} cannot bind: {}", kind, index, error);
        }
        return material;
    }
    if (previous.material != nullptr && !previous.bShared && bSameFamily) {
        Material* material = previous.material;
        if (bSameParams || applyParams(effective, material)) {
            return material;
        }
    }
    Material* material = instantiate(family, effective, privateSlotLabel(state, kind, index), error);
    if (material == nullptr) {
        bComplete = false;
        YA_CORE_ERROR("{}: material slot {} cannot bind: {}", kind, index, error);
    }
    return material;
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

    const size_t                     previousCount = state._runtimeMaterials.size();
    std::vector<std::string>         families;
    std::vector<std::string>         sourceKeys;
    std::vector<uint64_t>            paramsTypes;
    std::vector<std::vector<uint8_t>> paramsBytes;
    std::vector<Material*>           materials;
    std::vector<bool>                shared;
    families.reserve(slots.size());
    sourceKeys.reserve(slots.size());
    paramsTypes.reserve(slots.size());
    paramsBytes.reserve(slots.size());
    materials.reserve(slots.size());
    shared.reserve(slots.size());

    bool complete = true;
    for (std::size_t index = 0; index < slots.size(); ++index) {
        const FMaterialSlot& slot = slots[index];
        if (slot.isEmpty()) {
            families.emplace_back();
            sourceKeys.emplace_back();
            paramsTypes.push_back(0);
            paramsBytes.emplace_back();
            materials.push_back(nullptr);
            shared.push_back(false);
            retireSlotAt(state, index, previousCount);
            continue;
        }

        const FPreviousBinding previous = previousBinding(state, index, previousCount);
        const std::string     sourceKey = sourceKeyForSlot(slot);
        if (previous.material != nullptr && previous.sourceKey == sourceKey) {
            // Authoring input and bound material are unchanged: reuse the
            // existing instance without walking reflection again.
            families.push_back(previous.family);
            sourceKeys.push_back(sourceKey);
            paramsTypes.push_back(previous.params.type);
            paramsBytes.push_back(previous.params.bytes);
            materials.push_back(previous.material);
            shared.push_back(previous.bShared);
            continue;
        }

        FMaterialResolveContext context;
        FComposedMaterialParams effective;
        std::string             family;
        std::string             error;
        if (!composeOnly(slot, context, effective, family, error)) {
            YA_CORE_ERROR("{}: material slot {} cannot resolve: {}", kind, index, error);
            families.emplace_back();
            sourceKeys.emplace_back();
            paramsTypes.push_back(0);
            paramsBytes.emplace_back();
            materials.push_back(nullptr);
            shared.push_back(false);
            retireSlotAt(state, index, previousCount);
            complete = false;
            continue;
        }

        const FParamsSnapshot snapshot = snapshotParams(effective, family, error);
        if (!snapshot.valid()) {
            YA_CORE_ERROR("{}: material slot {} cannot snapshot params: {}", kind, index, error);
        }
        const bool bSameFamily = previous.family == family;
        const bool bSameParams = sameParams(previous.params, effective);

        Material* material = selectSlotMaterial(slot, state, index, previous, bSameFamily, bSameParams, effective,
                                                snapshot, family, kind, error, complete);

        // A failed bind must not throw away the last good instance. Keep its
        // bind state so the next extraction can retry the edit.
        const bool bKeptPrevious = material == nullptr && previous.material != nullptr;
        FParamsSnapshot nextSnapshot = snapshot;
        if (bKeptPrevious) {
            material     = previous.material;
            family       = previous.family;
            nextSnapshot = previous.params;
        }
        if (previous.material != nullptr && previous.material != material) {
            retireIfPrivate(previous.material, previous.bShared);
        }
        families.push_back(family);
        sourceKeys.push_back(bKeptPrevious ? previous.sourceKey : sourceKey);
        paramsTypes.push_back(nextSnapshot.type);
        paramsBytes.push_back(std::move(nextSnapshot.bytes));
        materials.push_back(material);
        shared.push_back(bKeptPrevious ? previous.bShared : slot.hasAsset());
    }

    // Slots removed since the previous bind release their private instance.
    for (std::size_t index = slots.size(); index < previousCount; ++index) {
        retireIfPrivate(state._runtimeMaterials[index],
                        index < state._runtimeMaterialShared.size() &&
                            state._runtimeMaterialShared[index]);
    }

    state._runtimeMaterialFamilies = std::move(families);
    state._runtimeSourceKeys       = std::move(sourceKeys);
    state._runtimeParamsTypes      = std::move(paramsTypes);
    state._runtimeParamsBytes      = std::move(paramsBytes);
    state._runtimeMaterials        = std::move(materials);
    state._runtimeMaterialShared   = std::move(shared);
    return complete;
}

Material* MaterialRuntimeCache::bindTerrain(Scene& scene, entt::entity entity, const FMaterialSlot& slot,
                                            std::string& outFamily)
{
    FMaterialSlotRuntimeState&       state = terrainStates()[FTerrainStateKey{&scene, static_cast<uint32_t>(entity)}];
    const std::vector<FMaterialSlot> slots{slot};
    bindSlots(state, slots, "Terrain");
    outFamily = state._runtimeMaterialFamilies.empty() ? std::string{} : state._runtimeMaterialFamilies.front();
    return state._runtimeMaterials.empty() ? nullptr : state._runtimeMaterials.front();
}

void MaterialRuntimeCache::releaseTerrain(Scene& scene, entt::entity entity)
{
    auto&      states = terrainStates();
    const auto it     = states.find(FTerrainStateKey{&scene, static_cast<uint32_t>(entity)});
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

void MaterialRuntimeCache::releaseSceneTerrains(const Scene* scene)
{
    auto& states = terrainStates();
    for (auto it = states.begin(); it != states.end();) {
        if (it->first.scene != scene) {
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

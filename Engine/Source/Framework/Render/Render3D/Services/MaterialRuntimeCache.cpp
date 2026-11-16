#include "Render3D/Services/MaterialRuntimeCache.h"

#include "Core/Log.h"
#include "Core/Reflection/ReflectionSerializer.h"
#include "ECS/Component/Mesh/MeshRendererComponent.h"
#include "Render3D/Material/MaterialFamilies.h"
#include "Render3D/Material/MaterialFactory.h"
#include "Resource/Core/Material/MaterialDocument.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ya
{

namespace
{

/// Retired materials stay alive until process shutdown: a recording may still
/// reference last frame's instance. Only switching family/source retires a
/// private instance; editing parameters updates the same Material* in place.
std::vector<Material*>& retiredMaterials()
{
    static std::vector<Material*> materials;
    return materials;
}

/// One entry per material asset UUID. Every entity referencing the same
/// document shares this Material* (and therefore its materialIndex), while a
/// document edit updates that instance in place instead of replacing it.
std::unordered_map<std::string, Material*>& sharedAssetMaterials()
{
    static std::unordered_map<std::string, Material*> materials;
    return materials;
}

struct FMaterialResolveContext
{
    AssetHandle<FMaterialDocument> parent;
};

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
    return true;
}

void retireIfPrivate(Material* material, bool bShared)
{
    if (material != nullptr && !bShared) {
        retiredMaterials().push_back(material);
    }
}

} // namespace

void MaterialRuntimeCache::retirePrivate(Material* material)
{
    if (material != nullptr) {
        retiredMaterials().push_back(material);
    }
}

bool MaterialRuntimeCache::bind(MeshRendererComponent& renderer)
{
    if (renderer.materials.empty()) {
        renderer.clearRuntimeMaterials();
        return true;
    }

    const size_t previousCount = renderer._runtimeMaterials.size();
    std::vector<std::string> keys;
    std::vector<std::string> families;
    std::vector<Material*>   materials;
    std::vector<bool>        shared;
    keys.reserve(renderer.materials.size());
    families.reserve(renderer.materials.size());
    materials.reserve(renderer.materials.size());
    shared.reserve(renderer.materials.size());

    bool complete = true;
    for (std::size_t index = 0; index < renderer.materials.size(); ++index) {
        const FMaterialSlot& slot = renderer.materials[index];
        if (slot.isEmpty()) {
            keys.push_back({});
            families.push_back({});
            materials.push_back(nullptr);
            shared.push_back(false);
            if (index < previousCount) {
                retireIfPrivate(renderer._runtimeMaterials[index],
                                index < renderer._runtimeMaterialShared.size() &&
                                    renderer._runtimeMaterialShared[index]);
            }
            continue;
        }

        FMaterialResolveContext context;
        FComposedMaterialParams effective;
        std::string key;
        std::string family;
        std::string error;
        if (!composeOnly(slot, context, effective, key, family, error)) {
            YA_CORE_ERROR("MeshRenderer: material slot {} cannot resolve: {}", index, error);
            keys.push_back({});
            families.push_back({});
            materials.push_back(nullptr);
            shared.push_back(false);
            if (index < previousCount) {
                retireIfPrivate(renderer._runtimeMaterials[index],
                                index < renderer._runtimeMaterialShared.size() &&
                                    renderer._runtimeMaterialShared[index]);
            }
            complete = false;
            continue;
        }

        Material* previous = index < previousCount ? renderer._runtimeMaterials[index] : nullptr;
        const bool previousShared =
            index < renderer._runtimeMaterialShared.size() && renderer._runtimeMaterialShared[index];
        const bool sameFamily = index < renderer._runtimeMaterialFamilies.size() &&
                                renderer._runtimeMaterialFamilies[index] == family;
        const bool sameKey = index < renderer._runtimeMaterialKeys.size() &&
                             renderer._runtimeMaterialKeys[index] == key;

        Material* material = nullptr;
        if (slot.hasAsset()) {
            auto& sharedMap = sharedAssetMaterials();
            const std::string assetKey = "asset:" + slot.asset.getAssetId().toString();
            const bool sameSlotKey = index < renderer._runtimeMaterialKeys.size() &&
                                     renderer._runtimeMaterialKeys[index] == key;
            const auto it = sharedMap.find(assetKey);
            if (it != sharedMap.end() && sameSlotKey) {
                material = it->second;
            }
            else if (it != sharedMap.end() && updateExisting(family, effective, it->second)) {
                material = it->second;
            }
            else {
                const std::string label = "SharedMaterial#" + slot.asset.getAssetId().toString();
                material = encode(family, effective, label, error);
                if (material != nullptr) {
                    if (it != sharedMap.end()) {
                        retiredMaterials().push_back(it->second);
                    }
                    sharedMap[assetKey] = material;
                }
                else {
                    complete = false;
                    YA_CORE_ERROR("MeshRenderer: material slot {} cannot encode: {}", index, error);
                }
            }
        }
        else if (previous != nullptr && !previousShared && sameFamily) {
            material = previous;
            if (!sameKey && !updateExisting(family, effective, material)) {
                material = encode(family, effective,
                                  "MeshRenderer#" +
                                      std::to_string(reinterpret_cast<uintptr_t>(&renderer)) + "_" +
                                      std::to_string(index),
                                  error);
                if (material == nullptr) {
                    complete = false;
                    YA_CORE_ERROR("MeshRenderer: material slot {} cannot encode: {}", index, error);
                }
            }
        }
        else {
            material = encode(family, effective,
                              "MeshRenderer#" + std::to_string(reinterpret_cast<uintptr_t>(&renderer)) + "_" +
                                  std::to_string(index),
                              error);
            if (material == nullptr) {
                complete = false;
                YA_CORE_ERROR("MeshRenderer: material slot {} cannot encode: {}", index, error);
            }
        }

        if (previous != nullptr && previous != material) {
            retireIfPrivate(previous, previousShared);
        }
        keys.push_back(std::move(key));
        families.push_back(std::move(family));
        materials.push_back(material);
        shared.push_back(slot.hasAsset());
    }

    // Slots removed since the previous bind release their private instance.
    for (std::size_t index = renderer.materials.size(); index < previousCount; ++index) {
        retireIfPrivate(renderer._runtimeMaterials[index],
                        index < renderer._runtimeMaterialShared.size() &&
                            renderer._runtimeMaterialShared[index]);
    }

    renderer._runtimeMaterialKeys        = std::move(keys);
    renderer._runtimeMaterialFamilies    = std::move(families);
    renderer._runtimeMaterials           = std::move(materials);
    renderer._runtimeMaterialShared      = std::move(shared);
    renderer._runtimeMaterialComponents.clear();
    renderer._runtimeTextureSlots.clear();
    return complete;
}

} // namespace ya

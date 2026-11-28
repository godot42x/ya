#include "Core/Common/AssetTypeRegistry.h"

#include "Core/Log.h"

#include <mutex>

namespace ya
{

namespace
{

struct FStoreSnapshot
{
    IAssetStore*             store = nullptr;
    std::vector<std::string> extensions;
};

std::vector<FStoreSnapshot> snapshotStores(const std::vector<AssetTypeDesc>& entries)
{
    std::vector<FStoreSnapshot> stores;
    stores.reserve(entries.size());
    for (const AssetTypeDesc& desc : entries) {
        if (desc.store == nullptr) {
            continue;
        }
        stores.push_back(FStoreSnapshot{desc.store, desc.extensions});
    }
    return stores;
}

std::vector<IAssetStore*> storesForPath(const std::vector<FStoreSnapshot>& stores, const std::string& path)
{
    size_t best = 0;
    for (const FStoreSnapshot& store : stores) {
        for (const std::string& extension : store.extensions) {
            if (assetPathHasExtension(path, extension) && extension.size() > best) {
                best = extension.size();
            }
        }
    }

    std::vector<IAssetStore*> chosen;
    if (best == 0) {
        // No document extension: a registerAsset name. Every store looks the
        // key up and ignores the ones it does not hold.
        chosen.reserve(stores.size());
        for (const FStoreSnapshot& store : stores) {
            chosen.push_back(store.store);
        }
        return chosen;
    }

    for (const FStoreSnapshot& store : stores) {
        for (const std::string& extension : store.extensions) {
            if (extension.size() == best && assetPathHasExtension(path, extension)) {
                chosen.push_back(store.store);
                break;
            }
        }
    }
    return chosen;
}

} // namespace

bool AssetTypeDesc::ownsPath(const std::string& path) const
{
    for (const std::string& extension : extensions) {
        if (assetPathHasExtension(path, extension)) {
            return true;
        }
    }
    return false;
}

AssetTypeRegistry& AssetTypeRegistry::get()
{
    static AssetTypeRegistry registry;
    return registry;
}

void AssetTypeRegistry::registerType(AssetTypeDesc desc)
{
    std::lock_guard lock(_mutex);
    const auto applyPending = [this](AssetTypeDesc& row)
    {
        const auto pending = _pendingRuntimeSources.find(row.resourceType);
        if (pending != _pendingRuntimeSources.end()) {
            row.runtimeSource = pending->second;
            _pendingRuntimeSources.erase(pending);
        }
    };

    for (AssetTypeDesc& existing : _entries) {
        if (existing.refType == desc.refType) {
            // Lazy ref collection may have registered the type without its
            // document store first; a later registerDocument owns that field.
            if (desc.store != nullptr && existing.store == nullptr) {
                existing.store           = desc.store;
                existing.isDocument      = desc.isDocument;
                existing.documentVersion = desc.documentVersion;
                if (!desc.extensions.empty()) {
                    existing.extensions = std::move(desc.extensions);
                }
            }
            else if (desc.store == nullptr && existing.store != nullptr) {
                // Keep the richer document row.
                applyPending(existing);
                return;
            }
            else {
                existing = std::move(desc);
            }
            applyPending(existing);
            return;
        }
    }
    _entries.push_back(std::move(desc));
    applyPending(_entries.back());
}

bool AssetTypeRegistry::setRuntimeSource(type_index_t resourceType, IAssetSlotSource* source)
{
    ensureAssetRefTypesRegistered();
    std::lock_guard lock(_mutex);
    for (AssetTypeDesc& desc : _entries) {
        if (desc.resourceType == resourceType) {
            desc.runtimeSource = source;
            _pendingRuntimeSources.erase(resourceType);
            return true;
        }
    }
    _pendingRuntimeSources[resourceType] = source;
    return false;
}

std::optional<AssetTypeDesc> AssetTypeRegistry::findByRefType(type_index_t type) const
{
    ensureAssetRefTypesRegistered();
    std::lock_guard lock(_mutex);
    for (const AssetTypeDesc& desc : _entries) {
        if (desc.refType == type) {
            return desc;
        }
    }
    return std::nullopt;
}

std::optional<AssetTypeDesc> AssetTypeRegistry::findByResourceType(type_index_t type) const
{
    ensureAssetRefTypesRegistered();
    std::lock_guard lock(_mutex);
    for (const AssetTypeDesc& desc : _entries) {
        if (desc.resourceType == type) {
            return desc;
        }
    }
    return std::nullopt;
}

std::optional<AssetTypeDesc> AssetTypeRegistry::findByPath(const std::string& path) const
{
    ensureAssetRefTypesRegistered();
    std::lock_guard lock(_mutex);
    const AssetTypeDesc* best     = nullptr;
    size_t               bestSize = 0;
    for (const AssetTypeDesc& desc : _entries) {
        for (const std::string& extension : desc.extensions) {
            if (assetPathHasExtension(path, extension) && extension.size() > bestSize) {
                best     = &desc;
                bestSize = extension.size();
            }
        }
    }
    if (best == nullptr) {
        return std::nullopt;
    }
    return *best;
}

std::vector<IAssetStore*> AssetTypeRegistry::stores() const
{
    std::lock_guard lock(_mutex);
    std::vector<IAssetStore*> out;
    out.reserve(_entries.size());
    for (const AssetTypeDesc& desc : _entries) {
        if (desc.store != nullptr) {
            out.push_back(desc.store);
        }
    }
    return out;
}

bool AssetTypeRegistry::unloadPath(const std::string& path)
{
    std::vector<FStoreSnapshot> snapshot;
    {
        std::lock_guard lock(_mutex);
        snapshot = snapshotStores(_entries);
    }
    bool any = false;
    for (IAssetStore* store : storesForPath(snapshot, path)) {
        any = store->unload(path) || any;
    }
    return any;
}

void AssetTypeRegistry::invalidatePath(const std::string& path)
{
    std::vector<FStoreSnapshot> snapshot;
    {
        std::lock_guard lock(_mutex);
        snapshot = snapshotStores(_entries);
    }
    for (IAssetStore* store : storesForPath(snapshot, path)) {
        store->invalidate(path);
    }
}

std::string assetTypeNameForRefType(type_index_t type)
{
    const std::optional<AssetTypeDesc> desc = AssetTypeRegistry::get().findByRefType(type);
    return desc ? desc->name : std::string{};
}

std::vector<std::string> assetTypeExtensions(type_index_t refType)
{
    const std::optional<AssetTypeDesc> desc = AssetTypeRegistry::get().findByRefType(refType);
    return desc ? desc->extensions : std::vector<std::string>{};
}

std::string assetTypeExtension(type_index_t refType)
{
    const std::vector<std::string> extensions = assetTypeExtensions(refType);
    return extensions.empty() ? std::string{} : extensions.front();
}

} // namespace ya

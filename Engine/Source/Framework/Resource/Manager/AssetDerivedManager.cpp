#include "Resource/Manager/AssetDerivedManager.h"

#include "Resource/Core/Meta/AssetDecoder.h"
#include "Resource/Core/Meta/AssetRegistry.h"

namespace ya
{

AssetDerivedManager::AssetDerivedManager(std::filesystem::path derivedRoot)
    : _derived(std::move(derivedRoot))
{
}

std::string AssetDerivedManager::ownerGeneration(const AssetId& owner)
{
    std::lock_guard lock(_mutex);
    const auto      it = _ownerGenerations.find(owner);
    if (it != _ownerGenerations.end()) {
        return it->second;
    }
    FDerivedCurrent current;
    std::string     error;
    std::string     generation;
    if (_derived.loadCurrent(owner, current, error)) {
        generation = current.generation;
    }
    _ownerGenerations.emplace(owner, generation);
    return generation;
}

AssetSlotHandle AssetDerivedManager::acquire(const AssetRecord& record, type_index_t refType,
                                             const std::string& sourcePath, bool bPackaged, std::string& error)
{
    const AssetId owner = record.ownerUuid;
    // The owner's Derived generation is the content version: a re-import
    // publishes a new generation, so the old slot stops matching the identity
    // without being mutated.
    const std::string generation = (bPackaged || owner.isNil()) ? std::string{} : ownerGeneration(owner);
    const FIdentityKey key{refType, record.uuid, generation};
    {
        std::lock_guard lock(_mutex);
        const auto      it = _slots.find(key);
        if (it != _slots.end()) {
            return it->second.slot;
        }
    }

    // Decode outside the lock: a decoder may acquire other refs (a material
    // resolving its textures), which would re-enter this manager.
    AssetSlotHandle slot = AssetDecoderRegistry::get().decode(record, sourcePath, bPackaged, error);
    if (!slot) {
        return {};
    }

    {
        std::lock_guard lock(_mutex);
        // Another thread may have decoded the same identity while the lock was
        // released; keep the first slot so every ref shares one instance.
        const auto [it, inserted] = _slots.emplace(key, FEntry{owner, slot});
        return inserted ? slot : it->second.slot;
    }
}

void AssetDerivedManager::refreshOwner(const AssetId& owner)
{
    std::lock_guard lock(_mutex);
    _ownerGenerations.erase(owner);
    // Reclaim old generations of this owner that no ref holds any more; the
    // ones still in use stay cached until their refs drop.
    for (auto it = _slots.begin(); it != _slots.end();) {
        if (it->second.owner == owner && it->second.slot.use_count() == 1) {
            it = _slots.erase(it);
        }
        else {
            ++it;
        }
    }
}

size_t AssetDerivedManager::forgetOwner(const AssetId& owner)
{
    std::lock_guard lock(_mutex);
    _ownerGenerations.erase(owner);
    size_t erased = 0;
    for (auto it = _slots.begin(); it != _slots.end();) {
        if (it->second.owner == owner) {
            it = _slots.erase(it);
            ++erased;
        }
        else {
            ++it;
        }
    }
    return erased;
}

size_t AssetDerivedManager::collectUnused()
{
    std::lock_guard lock(_mutex);
    size_t          released = 0;
    for (auto it = _slots.begin(); it != _slots.end();) {
        if (it->second.slot.use_count() == 1) {
            it = _slots.erase(it);
            ++released;
        }
        else {
            ++it;
        }
    }
    return released;
}

void AssetDerivedManager::clear()
{
    std::lock_guard lock(_mutex);
    _ownerGenerations.clear();
    _slots.clear();
}

size_t AssetDerivedManager::size() const
{
    std::lock_guard lock(_mutex);
    return _slots.size();
}

} // namespace ya

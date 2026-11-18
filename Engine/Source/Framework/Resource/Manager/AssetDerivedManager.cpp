#include "Resource/Manager/AssetDerivedManager.h"

#include "Resource/Core/Meta/AssetDecoder.h"
#include "Resource/Core/Meta/AssetRegistry.h"

namespace ya
{

AssetSlotHandle AssetDerivedManager::acquire(const AssetRecord& record, type_index_t refType,
                                             const std::string& sourcePath, bool bPackaged, std::string& error)
{
    const FIdentityKey key{refType, record.uuid};
    {
        std::lock_guard lock(_mutex);
        const auto      it = _slots.find(key);
        if (it != _slots.end()) {
            return it->second;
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
        const auto [it, inserted] = _slots.emplace(key, slot);
        return inserted ? slot : it->second;
    }
}

size_t AssetDerivedManager::collectUnused()
{
    std::lock_guard lock(_mutex);
    size_t          released = 0;
    for (auto it = _slots.begin(); it != _slots.end();) {
        if (it->second.use_count() == 1) {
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
    _slots.clear();
}

size_t AssetDerivedManager::size() const
{
    std::lock_guard lock(_mutex);
    return _slots.size();
}

} // namespace ya

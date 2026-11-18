#pragma once

#include "Core/Common/AssetId.h"
#include "Core/Common/AssetSlot.h"
#include "Core/TypeIndex.h"

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace ya
{

struct AssetRecord;

/// Slot identity table for decoded derived products (a glTF mesh, material or
/// prefab subasset that has neither an IAssetStore nor an IAssetSlotSource of
/// its own).
///
/// Caching belongs to the resource layer: AssetManager decides when slots are
/// forgotten (clearCache, teardown, collectUnused), while the ref resolver only
/// asks for one identity and keeps no state of its own. The table holds a
/// strong reference to each slot, so a slot survives exactly while the table
/// or a ref holds it; release is reference-count driven -- collectUnused()
/// drops entries nobody else references and no background GC pass exists.
class AssetDerivedManager
{
  public:
    /// The shared slot for this identity, decoding on the first miss.
    AssetSlotHandle acquire(const AssetRecord& record, type_index_t refType, const std::string& sourcePath,
                            bool bPackaged, std::string& error);

    /// Drop entries whose only owner is this table (use_count() == 1) and
    /// return how many were released. Slots still held by refs stay cached so
    /// every ref keeps reading one slot.
    size_t collectUnused();

    /// Forget every identity (cache clear / teardown / catalog refresh).
    void clear();

    size_t size() const;

  private:
    struct FIdentityKey
    {
        type_index_t refType = 0;
        AssetId      uuid{};

        bool operator==(const FIdentityKey& other) const = default;
    };

    struct FIdentityKeyHash
    {
        std::size_t operator()(const FIdentityKey& key) const noexcept
        {
            return std::hash<type_index_t>{}(key.refType) ^
                   (std::hash<AssetId>{}(key.uuid) * 1099511628211ull);
        }
    };

    mutable std::mutex _mutex;
    std::unordered_map<FIdentityKey, AssetSlotHandle, FIdentityKeyHash> _slots;
};

} // namespace ya

#pragma once

#include "Core/Common/AssetId.h"
#include "Core/Common/AssetSlot.h"
#include "Core/TypeIndex.h"
#include "Resource/Core/Meta/DerivedCache.h"

#include <filesystem>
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
///
/// The owner's Derived generation is part of the identity: re-importing a
/// model publishes a new generation, so new refs decode the new product while
/// refs still bound to the old generation keep reading their slot. freshness
/// is a dirty mark -- refreshOwner() forces the next acquire to re-read
/// current.json.
class YA_RESOURCE_API AssetDerivedManager
{
  public:
    explicit AssetDerivedManager(std::filesystem::path derivedRoot = {});

    /// The shared slot for this identity, decoding on the first miss.
    AssetSlotHandle acquire(const AssetRecord& record, type_index_t refType, const std::string& sourcePath,
                            bool bPackaged, std::string& error);

    /// Mark one owner's generation stale (asset/meta changed); the next acquire
    /// re-reads current.json and lands on the new generation key.
    void refreshOwner(const AssetId& owner);

    /// Forget every slot of one owner (explicit unload of its source asset).
    /// Returns how many slots were dropped.
    size_t forgetOwner(const AssetId& owner);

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
        std::string  generation;

        bool operator==(const FIdentityKey& other) const = default;
    };

    struct FIdentityKeyHash
    {
        std::size_t operator()(const FIdentityKey& key) const noexcept
        {
            std::size_t h = std::hash<type_index_t>{}(key.refType) ^
                            (std::hash<AssetId>{}(key.uuid) * 1099511628211ull);
            h ^= std::hash<std::string>{}(key.generation) + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
            return h;
        }
    };

    struct FEntry
    {
        AssetId         owner{};
        AssetSlotHandle slot;
    };

    std::string ownerGeneration(const AssetId& owner);

    mutable std::mutex _mutex;
    DerivedCache       _derived;
    std::unordered_map<AssetId, std::string> _ownerGenerations;
    std::unordered_map<FIdentityKey, FEntry, FIdentityKeyHash> _slots;
};

} // namespace ya

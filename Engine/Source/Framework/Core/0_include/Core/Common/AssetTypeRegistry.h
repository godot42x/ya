#pragma once

#include "Core/Api.h"
#include "Core/Common/AssetSlot.h"
#include "Core/TypeIndex.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <string>
#include <string_view>
#include <vector>

namespace ya
{

class IAssetSlotSource;

// Type-erased document (or other) slot table. Texture / Model / Mesh register
// a description only; their store pointer stays null.
class IAssetStore
{
  public:
    virtual ~IAssetStore() = default;

    // Slot handles are shared_ptr<const AssetSlot<T>>; const void keeps that const.
    virtual AssetSlotHandle acquireErased(const std::string& path) = 0;
    virtual bool                  isLoaded(const std::string& path) const = 0;
    virtual bool                  unload(const std::string& path)         = 0;
    virtual void                  invalidate(const std::string& path)     = 0;
    virtual size_t                collectUnused()                          = 0;
    virtual void                  clear()                                  = 0;
    virtual bool                  ownsPath(const std::string& path) const  = 0;
};

template <typename T>
class IDocumentAssetStore : public IAssetStore
{
  public:
    virtual AssetHandle<T>      acquire(const std::string& path)                                      = 0;
    virtual void                registerAsset(const std::string& name, const std::shared_ptr<T>& asset) = 0;
    virtual std::shared_ptr<T>  get(const std::string& path) const                                    = 0;

    AssetSlotHandle acquireErased(const std::string& path) override { return acquire(path); }
};

[[nodiscard]] inline bool assetPathHasExtension(const std::string& path, const std::string& extension)
{
    return !extension.empty() && path.size() >= extension.size() &&
           path.compare(path.size() - extension.size(), extension.size(), extension) == 0;
}

/// What a shipped build may do with a file carrying this type's suffixes, as the
/// type declares it. The default is not a guess the packer makes for the type: a
/// type that knows its own trade answers here, and the packer reports that answer.
enum class EAssetPacking : uint8_t
{
    /// The type does not decide. The packer falls back to "a document, or a source
    /// the runtime reads through an importer, ships as authored bytes; everything
    /// else needs an offline producer". Only for types whose shipping story is
    /// exactly that default.
    Auto,
    /// The runtime reads these authored bytes, and the format's dependency producer
    /// proves the edge set, so the package closure is complete.
    Shippable,
    /// The runtime provider can read the file, but these bytes are import input: the
    /// shipped bytes are the cooked product, and the offline graph has no producer
    /// for the input's internal references. A package cannot prove the closure is
    /// complete, so it must refuse the file by name instead of calling it a leaf.
    NeedsProducer,
};

struct YA_CORE_API AssetTypeDesc
{
    std::string              name;
    std::string              displayName;
    std::vector<std::string> extensions;
    EAssetPacking            packing       = EAssetPacking::Auto;
    type_index_t             refType       = 0;
    type_index_t             resourceType  = 0;
    IAssetStore*             store         = nullptr;
    // Documents carry their identity in their own file head, not a sidecar.
    bool                     isDocument    = false;
    uint32_t                 documentVersion = 1;
    /// The type's references are uuids, its bytes carry no identity, and no
    /// importer produces a sidecar: the tooling must create one for authored
    /// source. Path-referenced documents (scenes, .yaui) leave this false.
    bool                     needsSidecarIdentity = false;
    // Runtime resource source (texture/model); documents use store instead.
    // Kept separate from IAssetStore so AssetManager clear/collect paths do
    // not double-own the same slots.
    IAssetSlotSource*        runtimeSource = nullptr;

    [[nodiscard]] bool ownsPath(const std::string& path) const;
};

// Process-wide list of asset types. Registration happens at static init and
// is mutex-guarded. Adding a document asset is one registerDocument call in
// that asset's cpp; the engine files do not grow a per-type branch.
/// ClassRegistry-driven collection of AssetRef types. Every concrete ref
/// declares its own AssetTypeDesc; this walks reflected classes and registers
/// any ref type not registered yet. Lazy and keyed by ClassRegistry::version(),
/// so a plugin that registers a ref later is picked up on the next query.
YA_CORE_API void ensureAssetRefTypesRegistered();

class YA_CORE_API AssetTypeRegistry
{
  private:
    mutable std::mutex       _mutex;
    std::vector<AssetTypeDesc> _entries;
    // A resource source may be installed before the lazy ref-type collection
    // has registered the type. Apply it when that row appears.
    std::unordered_map<type_index_t, IAssetSlotSource*> _pendingRuntimeSources;

  public:
    static AssetTypeRegistry& get();

    void registerType(AssetTypeDesc desc);

    /// Attach the runtime slot owner for a non-document resource type.
    /// Returns false when the type has not been registered yet.
    bool setRuntimeSource(type_index_t resourceType, IAssetSlotSource* source);

    /// Document asset: builds one store for T and records RefT as its ref type.
    /// The name, picker extensions and resource type come from
    /// RefT::assetTypeDesc(); the caller only supplies document version.
    /// Defined in AssetDocumentManager.h (the store implementation).
    template <typename T, typename Traits, typename RefT>
    static void registerDocument(uint32_t documentVersion = 1);

    /// Snapshot of every registered type (used by the registry scan to find
    /// document extensions).
    [[nodiscard]] std::vector<AssetTypeDesc> types() const
    {
        ensureAssetRefTypesRegistered();
        std::lock_guard lock(_mutex);
        return _entries;
    }

    [[nodiscard]] bool hasRefType(type_index_t type) const
    {
        std::lock_guard lock(_mutex);
        for (const AssetTypeDesc& desc : _entries) {
            if (desc.refType == type) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] std::optional<AssetTypeDesc> findByRefType(type_index_t type) const;
    [[nodiscard]] std::optional<AssetTypeDesc> findByResourceType(type_index_t type) const;
    [[nodiscard]] std::optional<AssetTypeDesc> findByPath(const std::string& path) const;
    [[nodiscard]] std::vector<IAssetStore*>    stores() const;

    template <typename T>
    [[nodiscard]] IDocumentAssetStore<T>* store() const
    {
        const std::optional<AssetTypeDesc> desc = findByResourceType(ya::type_index_v<T>);
        if (!desc || desc->store == nullptr) {
            return nullptr;
        }
        return static_cast<IDocumentAssetStore<T>*>(desc->store);
    }

    /// Unload every store that owns this path. A path with no registered
    /// extension is offered to every store, so a name installed with
    /// registerAsset (no file suffix) still unloads.
    bool unloadPath(const std::string& path);
    void invalidatePath(const std::string& path);
};

/// The asset type a reference field is typed for (contract 6.1 "kind"), or an
/// empty string when the ref type is not registered. The single place that turns
/// a ref type into the type name a registry record carries.
[[nodiscard]] YA_CORE_API std::string assetTypeNameForRefType(type_index_t type);

/// Every extension the type of `refType` declares, or an empty list when the ref
/// type is not registered. The single place that turns a type into the suffix list
/// a picker filters on.
[[nodiscard]] YA_CORE_API std::vector<std::string> assetTypeExtensions(type_index_t refType);

/// The canonical extension of `refType`: the first one the type declares, or an
/// empty string when the type is unknown or declares none. Writers append this
/// instead of spelling a suffix of their own; an empty answer is a caller error.
[[nodiscard]] YA_CORE_API std::string assetTypeExtension(type_index_t refType);

} // namespace ya

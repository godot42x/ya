#pragma once

#include "Core/Common/AssetId.h"
#include "Core/Common/AssetSlot.h"
#include "Core/Common/Types.h"
#include "Core/Reflection/Reflection.h"
#include "Core/System/VirtualFileSystem.h"
#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <utility>



namespace ya
{

// Forward declarations
struct Texture;
struct Model;
struct Mesh;

/// Canonical asset-path form shared by AssetRef and the resource layer
/// (mount-style `Engine:` prefixes, `\\` -> `/`, lexical normalization).
YA_CORE_API std::string canonicalizeAssetPath(std::string path);

enum class EAssetResolveState : uint8_t
{
    Empty = 0,
    Loading,
    Ready,
    Failed,
};

/// Base of every typed asset reference. A ref holds the asset's AssetId plus a
/// non-authoritative display hint; it never stores the path. Display/load paths
/// are always derived from the installed IAssetRefResolver (uuid -> current
/// path). The hint is only a fallback for diagnostics/UI when the resolver
/// cannot resolve the id yet, and is refreshed on save.
struct YA_CORE_API AssetRefBase
{
    YA_REFLECT_BEGIN(AssetRefBase)
    YA_REFLECT_END()


  protected:
    AssetId     _uuid;
    std::string _hint;

    // Resolve a path to its id and remember it as the hint, without binding
    // (safe to call from a base-class constructor, which cannot dispatch to the
    // derived rebind()). Null resolver => nil id, hint kept for display.
    void assignPath(const std::string &path);

  public:
    AssetRefBase() = default;
    virtual ~AssetRefBase() = default;
    explicit AssetRefBase(const std::string &path) { assignPath(path); }

    /// Re-derive the bound slot from the current AssetId.
    virtual void rebind() = 0;

    /// Nil id is Empty. Anything else a subclass does not refine reads as Failed.
    [[nodiscard]] virtual EAssetResolveState getResolveState() const
    {
        return _uuid.isNil() ? EAssetResolveState::Empty : EAssetResolveState::Failed;
    }

    [[nodiscard]] const AssetId     &getAssetId() const { return _uuid; }
    [[nodiscard]] const std::string &getHint() const { return _hint; }
    [[nodiscard]] bool               hasAsset() const { return !_uuid.isNil(); }

    /// True when this ref carries a usable identity (a uuid). A hint alone is a
    /// name, not an identity: it cannot be loaded and must not count as bound.
    /// getPath() still returns the hint for display, but consumers that decide
    /// whether to fall back to a default (e.g. RenderCompanionSpecs) must use
    /// this identity test, not the display string.
    [[nodiscard]] bool               hasPath() const { return !_uuid.isNil(); }

    /// Bind to an explicit id (deserialization / programmatic construction).
    void setAssetId(const AssetId &id, std::string hint)
    {
        _uuid = id;
        _hint = std::move(hint);
        rebind();
    }

    /// Current display path, derived from the resolver (never stored). Falls
    /// back to the hint when no resolver/id path is available.
    [[nodiscard]] std::string getPath() const;

    /// Resolve a path to an id (via the resolver) and bind it.
    void setPath(const std::string &path);
    static std::string normalizePath(std::string path);
};


struct YA_CORE_API TextureRef : public AssetRefBase
{
    YA_REFLECT_BEGIN(TextureRef, AssetRefBase)
    YA_REFLECT_END()
    YA_REFLECT_COPIES_AS_VALUE()

    AssetHandle<Texture> _handle;

    TextureRef() = default;
    explicit TextureRef(const std::string& path) : AssetRefBase(path) { rebind(); }

    Texture*           get() const { return isLoaded() ? _handle->resource.get() : nullptr; }
    ya::Ptr<Texture>   getShared() const { return isLoaded() ? _handle->resource : nullptr; }
    bool               isLoaded() const { return _handle && _handle->state == EAssetSlotState::Ready; }
    bool               isLoading() const { return _handle && _handle->state == EAssetSlotState::Loading; }
    EAssetResolveState getResolveState() const override;
    void               rebind() override;
};

struct YA_CORE_API ModelRef : public AssetRefBase
{
    YA_REFLECT_BEGIN(ModelRef, AssetRefBase)
    YA_REFLECT_END()
    YA_REFLECT_COPIES_AS_VALUE()

    AssetHandle<Model> _handle;

    ModelRef() = default;
    explicit ModelRef(const std::string& path) : AssetRefBase(path) { rebind(); }

    Model*              get() const { return isLoaded() ? _handle->resource.get() : nullptr; }
    ya::Ptr<Model>      getShared() const { return isLoaded() ? _handle->resource : nullptr; }
    bool                isLoaded() const { return _handle && _handle->state == EAssetSlotState::Ready; }
    bool                isLoading() const { return _handle && _handle->state == EAssetSlotState::Loading; }
    EAssetResolveState  getResolveState() const override;
    void                rebind() override;
};

struct YA_CORE_API MeshRef : public AssetRefBase
{
    YA_REFLECT_BEGIN(MeshRef, AssetRefBase)
    YA_REFLECT_END()
    YA_REFLECT_COPIES_AS_VALUE()

    // Meshes are not standalone assets: they live inside a Model, referenced
    // through MeshSource. The handle stays null; a bound MeshRef reads Failed.
    AssetHandle<Mesh> _handle;

    MeshRef() = default;
    explicit MeshRef(const std::string& path) : AssetRefBase(path) {}

    void rebind() override {}

    Mesh*               get() const { return isLoaded() ? _handle->resource.get() : nullptr; }
    ya::Ptr<Mesh>       getShared() const { return isLoaded() ? _handle->resource : nullptr; }
    bool                isLoaded() const { return _handle && _handle->state == EAssetSlotState::Ready; }
    bool                isLoading() const { return _handle && _handle->state == EAssetSlotState::Loading; }
    EAssetResolveState  getResolveState() const override;
};

// ============================================================================
// Asset Reference Resolution Interface
// ============================================================================

/// True when `typeIndex` is a ref type registered with AssetTypeRegistry.
YA_CORE_API bool isAssetRefType(type_index_t typeIndex);

/**
 * @brief Resource-layer hooks for the Core asset-ref types. The resource
 *        layer installs one at static-init time; pure GUI hosts have none and
 *        their refs read as Failed. All path knowledge is resolved here by
 *        AssetId -- Core never sees a stored path.
 */
struct IAssetRefResolver
{
    virtual ~IAssetRefResolver() = default;

    virtual AssetHandle<Texture> acquireTexture(const AssetId &id) const = 0;
    virtual AssetHandle<Model>   acquireModel(const AssetId &id) const = 0;

    /// Current path for an id (display/preview/load). nullopt when unknown.
    virtual std::optional<std::string> pathForUuid(const AssetId &id) const = 0;

    /// Id for a path (editor pick: file path -> uuid). nullopt when unknown.
    virtual std::optional<AssetId> uuidForPath(const std::string &path) const = 0;
};

YA_CORE_API const IAssetRefResolver *getAssetRefResolver();
YA_CORE_API void                    setAssetRefResolver(const IAssetRefResolver *resolver);

} // namespace ya

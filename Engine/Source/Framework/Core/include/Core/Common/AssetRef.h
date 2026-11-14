#pragma once

#include "Core/Common/AssetId.h"
#include "Core/Common/AssetSlot.h"
#include "Core/Common/AssetTypeRegistry.h"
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

    /// The type-level description (name, picker extensions, resource type).
    /// Every concrete ref declares its own; nothing outside the type keeps a
    /// parallel extension table.
    [[nodiscard]] virtual AssetTypeDesc assetTypeDesc() const = 0;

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

    /// Acquire the slot for one registered ref type. Returns the type-erased
    /// base; AssetRef<T>::rebind casts it back to AssetSlot<T>.
    virtual AssetSlotHandle acquire(type_index_t refType, const AssetId &id) const = 0;

    /// Current path for an id (display/preview/load). nullopt when unknown.
    virtual std::optional<std::string> pathForUuid(const AssetId &id) const = 0;

    /// Id for a path (editor pick: file path -> uuid). nullopt when unknown.
    virtual std::optional<AssetId> uuidForPath(const std::string &path) const = 0;
};

YA_CORE_API const IAssetRefResolver *getAssetRefResolver();
YA_CORE_API void                    setAssetRefResolver(const IAssetRefResolver *resolver);


template <typename T>
struct AssetRef : AssetRefBase
{
    AssetHandle<T> _handle;

    AssetRef() = default;
    explicit AssetRef(const std::string& path) : AssetRefBase(path) {}

    T*                 get() const { return isLoaded() ? _handle->resource.get() : nullptr; }
    std::shared_ptr<T> getShared() const { return isLoaded() ? _handle->resource : nullptr; }
    bool               isLoaded() const { return _handle && _handle->state == EAssetSlotState::Ready; }
    bool               isLoading() const { return _handle && _handle->state == EAssetSlotState::Loading; }

    EAssetResolveState getResolveState() const override
    {
        if (_uuid.isNil()) {
            return EAssetResolveState::Empty;
        }
        if (!_handle) {
            return EAssetResolveState::Failed;
        }
        switch (_handle->state) {
        case EAssetSlotState::Loading:
            return EAssetResolveState::Loading;
        case EAssetSlotState::Ready:
            return EAssetResolveState::Ready;
        case EAssetSlotState::Failed:
            return EAssetResolveState::Failed;
        }
        return EAssetResolveState::Failed;
    }

    void rebind() override
    {
        _handle.reset();
        if (_uuid.isNil()) {
            return;
        }
        const IAssetRefResolver* resolver = getAssetRefResolver();
        if (resolver == nullptr) {
            return;
        }
        _handle = std::static_pointer_cast<const AssetSlot<T>>(
            resolver->acquire(assetTypeDesc().refType, _uuid));
    }
};

struct YA_CORE_API TextureRef : public AssetRef<Texture>
{
    YA_REFLECT_BEGIN(TextureRef, AssetRefBase)
    YA_REFLECT_END()
    YA_REFLECT_COPIES_AS_VALUE()

    TextureRef() = default;
    explicit TextureRef(const std::string& path) : AssetRef<Texture>(path) { rebind(); }

    [[nodiscard]] AssetTypeDesc assetTypeDesc() const override
    {
        return AssetTypeDesc{
            .name         = "Texture",
            .displayName  = "Select Texture",
            .extensions   = {".png", ".jpg", ".jpeg", ".tga", ".bmp", ".dds", ".hdr", ".ktx", ".ktx2"},
            .refType      = type_index_v<TextureRef>,
            .resourceType = type_index_v<Texture>,
        };
    }
};

struct YA_CORE_API ModelRef : public AssetRef<Model>
{
    YA_REFLECT_BEGIN(ModelRef, AssetRefBase)
    YA_REFLECT_END()
    YA_REFLECT_COPIES_AS_VALUE()

    ModelRef() = default;
    explicit ModelRef(const std::string& path) : AssetRef<Model>(path) { rebind(); }

    [[nodiscard]] AssetTypeDesc assetTypeDesc() const override
    {
        return AssetTypeDesc{
            .name         = "Model",
            .displayName  = "Select Model",
            .extensions   = {".obj", ".fbx", ".gltf", ".glb", ".dae"},
            .refType      = type_index_v<ModelRef>,
            .resourceType = type_index_v<Model>,
        };
    }
};

struct YA_CORE_API MeshRef : public AssetRef<Mesh>
{
    YA_REFLECT_BEGIN(MeshRef, AssetRefBase)
    YA_REFLECT_END()
    YA_REFLECT_COPIES_AS_VALUE()

    MeshRef() = default;
    explicit MeshRef(const std::string& path) : AssetRef<Mesh>(path) { rebind(); }

    // Meshes are not standalone assets; there is no slot to acquire.
    void rebind() override {}

    [[nodiscard]] AssetTypeDesc assetTypeDesc() const override
    {
        return AssetTypeDesc{
            .name         = "Mesh",
            .displayName  = "Select Model",
            .extensions   = {".obj", ".fbx", ".gltf", ".glb", ".dae"},
            .refType      = type_index_v<MeshRef>,
            .resourceType = type_index_v<Mesh>,
        };
    }
};

} // namespace ya

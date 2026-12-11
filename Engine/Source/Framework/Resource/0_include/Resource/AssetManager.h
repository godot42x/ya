#pragma once

#include <memory>
#include <optional>
#include <string>
#include <unordered_map>

#include "Core/Common/AssetSlot.h"
#include "Core/TypeIndex.h"
#include "Resource/AssetManagerTypes.h"
#include "Resource/Core/Meta/AssetMeta.h"
#include "Core/ResourceRegistry.h"


namespace ya
{

class AssetTextureManager;
class AssetDerivedManager;
struct AssetRecord;
struct IRender;

// Asset type taxonomy is owned by AssetTypeRegistry (Core/Common/AssetTypeRegistry.h);
// there is no parallel asset-type enum.

class YA_RESOURCE_API AssetManager : public IResourceCache
{
  public:
    using TextureBatchMemoryHandle      = AssetTextureBatchMemoryHandle;
    using ETextureColorSpace            = AssetTextureColorSpace;
    using ETextureSourceKind            = AssetTextureSourceKind;
    using ETexturePayloadType           = AssetTexturePayloadType;
    using ETextureDecodePrecision       = AssetTextureDecodePrecision;
    using ETextureChannelPolicy         = AssetTextureChannelPolicy;
    using ETextureUploadStrategy        = AssetTextureUploadStrategy;
    using ETextureTranscodeTarget       = AssetTextureTranscodeTarget;
    using TextureFormatTraits           = AssetTextureFormatTraits;
    using TextureSourceInfo             = AssetTextureSourceInfo;
    using ResolvedTextureImportSettings = AssetResolvedTextureImportSettings;
    using TextureMemoryBlock            = AssetTextureMemoryBlock;
    using TextureBatchMemory            = AssetTextureBatchMemory;
    using TextureReadyCallback          = AssetTextureReadyCallback;
    using TextureBatchReadyCallback     = AssetTextureBatchReadyCallback;
    using TextureLoadRequest            = AssetTextureLoadRequest;
    using TextureBatchLoadRequest       = AssetTextureBatchLoadRequest;
    using TextureBatchMemoryLoadRequest = AssetTextureBatchMemoryLoadRequest;

    /// Returns the traits for a supported texture upload format, or nullptr if unknown.
    static const TextureFormatTraits* getFormatTraits(EFormat::T format);
    static std::string canonicalizeAssetPath(std::string path);
    static std::string normalizeAssetPath(std::string path);

    /// Normalize a script asset path (lexical + VFS) without depending on the
    /// Lua script component; shared by scene serialization and the script
    /// runtime.
    static std::string normalizeScriptAssetPath(std::string_view path);

  private:
    friend class AssetTextureManager;

    //  use file as a renderTargets
    std::unordered_map<FName, stdptr<Texture>> _renderTexture;

    // Meta cache: assetPath -> loaded AssetMeta
    std::unordered_map<std::string, AssetMeta> _metaCache;

    // Monotonic epoch bumped from texture slot updates. The GUI texture
    // catalog reads it as a single "something changed" signal; per-path
    // versions are the slot generation, not a side table.
    uint64_t _resourceVersionEpoch = 0;

    std::unique_ptr<AssetTextureManager> _textureManager;
    std::unique_ptr<AssetDerivedManager> _derivedManager;
    IRender*                             _render = nullptr;

  public:
    static AssetManager* get();

    // IResourceCache interface
    void  clearCache() override;
    FName getCacheName() const override { return "AssetManager"; }

    AssetManager();
    ~AssetManager();

    /// Textures still decoding. Automation waits on this before capturing: a model resolves
    /// before its material's textures do, and a capture in that window records a state that
    /// never comes back.
    [[nodiscard]] size_t pendingTextureLoadCount() const;

    void    setRender(IRender* render) { _render = render; }
    IRender* getRender() const { return _render; }

    /// Injected frame-task sink (bound by the Host; no App access from here).
    /// When unset, tasks run inline (fallback for non-Host environments).
    static void setFrameTaskSink(std::function<void(std::function<void()>)> sink);

    // ── Meta system ─────────────────────────────────────────────────────

    const AssetMeta& getOrLoadMeta(const std::string& assetPath);
    const AssetMeta& reloadMeta(const std::string& assetPath);

    /// Tooling/editor only: give `path` (a mount spelling or host path) a
    /// source-side identity when it has none, then refresh the resolver
    /// catalog. Returns the uuid, or nullopt with `error` when the source has
    /// no registered type or the sidecar cannot be written. The runtime never
    /// calls this: it does not write files.
    [[nodiscard]] std::optional<AssetId> ensureAssetIdentity(const std::string& path, std::string& error);

    // ── Default loading (async) ─────────────────────────────────────────
    //
    // loadTexture() is ASYNC by default: it returns the shared slot for the
    // request (same slot for the same request identity); it turns Ready or
    // Failed on the game thread when the decode completes. onReady fires once
    // with the resource or null.
    //
    // Use loadTextureSync() for must-have-now textures; it returns
    // shared_ptr<T> directly (guaranteed non-null on success).

    AssetHandle<Texture> loadTexture(const TextureLoadRequest& request);

    /// Runtime slot acquisition for an asset reference. The manager checks its
    /// identity cache before the generic decoder is allowed to read a Derived
    /// manifest or hash the source file.
    AssetSlotHandle acquireTextureAsset(const AssetRecord& record, const std::string& sourcePath, bool bPackaged,
                                        std::string& error);

    /// Runtime slot for a decoded derived product (a glTF subasset with no
    /// store or slot source of its own). The manager owns the identity cache;
    /// the ref resolver only resolves the path and asks here.
    AssetSlotHandle acquireDerivedAssetSlot(const AssetRecord& record, type_index_t refType,
                                            const std::string& sourcePath, bool bPackaged, std::string& error);

    /// Forget cached derived slots (catalog refresh; slots held by refs keep
    /// living until those refs release them).
    void clearDerivedAssetSlots();

    void                     loadTextureBatch(const TextureBatchLoadRequest& request);
    TextureBatchMemoryHandle loadTextureBatchIntoMemory(const TextureBatchMemoryLoadRequest& request);
    bool                     consumeTextureBatchMemory(TextureBatchMemoryHandle handle, TextureBatchMemory& outBatchMemory);

    // ── Explicit synchronous loading ────────────────────────────────────

    std::shared_ptr<Texture> loadTextureSync(const std::string& name,
                                             const std::string& filepath,
                                             ETextureColorSpace colorSpace = ETextureColorSpace::SRGB);


    static TextureSourceInfo      inspectTextureSource(const std::string& filepath);
    /// Digest of the asset's effective texture import settings. Color space is
    /// part of this digest; callers do not pass it as a second identity key.
    static std::string            effectiveTextureSettingsHash(const AssetMeta& meta);
    ResolvedTextureImportSettings resolveTextureImportSettings(const std::string& filepath,
                                                               ETextureColorSpace codeHint);

    // ── Reference counting / auto-release ───────────────────────────────

    /**
     * @brief Remove cached resources whose only reference is the cache itself
     *        (shared_ptr use_count == 1).
     *        GPU-SAFE: deferred via DeferredDeletionQueue.
     */
    size_t collectUnused();

    /**
     * @brief Force-unload every cached variant of an asset path. Texture
     *        slots still held by refs turn Failed.
     *        GPU-SAFE: deferred via DeferredDeletionQueue.
     */
    void unload(const std::string& assetPath);

    struct CacheStats
    {
        size_t textureCount          = 0;
        size_t textureMemoryEstimate = 0;
        size_t derivedSlotCount      = 0;
    };
    CacheStats getStats() const;

    // ── Hot-reload ──────────────────────────────────────────────────────

    void onMetaFileChanged(const std::string& metaPath);
    void onAssetFileChanged(const std::string& assetPath);

    /// GUI texture-catalog signal. Advances when a texture slot is updated.
    uint64_t getResourceVersionEpoch() const { return _resourceVersionEpoch; }
    void     noteAssetEpoch();

    // ── Query ───────────────────────────────────────────────────────────

    std::shared_ptr<Texture> getTextureByPath(const std::string& filepath) const;
    std::shared_ptr<Texture> getTextureByName(const std::string& name) const;

    bool isTextureLoaded(const std::string& filepath) const;
    bool isTextureLoadedByName(const std::string& name) const;

    void registerTexture(const std::string& name, const stdptr<Texture>& texture);

    void invalidate(const std::string& filepath) override;

    static std::optional<EFormat::T> parseTextureFormatOverride(const std::string& formatName);
    static const char*               textureSourceKindName(ETextureSourceKind kind);
    static const char*               texturePayloadTypeName(ETexturePayloadType type);
    static const char*               textureColorSpaceName(ETextureColorSpace colorSpace);

    /// Check whether any texture slot of a path failed to load.
    bool isTextureLoadFailed(const std::string& filepath) const;

    /// Release all cached textures (GPU images). Hosts call this before
    /// tearing down the render backend / VMA allocator so dedicated image
    /// allocations are freed while the device is still alive. Slots still
    /// held by refs turn Failed.
    void clearTextures();

  private:
    static void dispatchToGameThread(std::function<void()> task);


    AssetTextureManager&       textureManager();
    const AssetTextureManager& textureManager() const;
};

} // namespace ya

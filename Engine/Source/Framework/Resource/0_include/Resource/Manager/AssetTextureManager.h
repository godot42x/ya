#pragma once

#include <functional>
#include <mutex>
#include <unordered_map>

#include "Core/Async/TaskQueue.h"
#include "Core/Common/AssetSlot.h"
#include "Resource/AssetManager.h"

namespace ya
{

class AssetTextureManager
{
  private:
    // What one slot update owes its subscribers: ready callbacks and update
    // observers, gathered under the manager lock and dispatched outside it.
    struct SlotUpdate
    {
        std::vector<AssetManager::TextureReadyCallback> readyCallbacks;
        std::vector<std::function<void()>>              updateObservers;
    };

    // One shared slot per request identity (see requestKey). The entry keeps
    // what a reload needs; the slot is what refs hold.
    struct TextureEntry
    {
        std::shared_ptr<AssetSlot<Texture>> slot;
        std::string                      filepath; // Derived payload actually decoded
        std::string                      sourcePath; // authored source spelling used for reload/invalidation
        AssetManager::ETextureColorSpace colorSpace = AssetManager::ETextureColorSpace::SRGB;
        // Channel count of the decoded payload. The cache memory estimate is
        // width * height * channels, and the texture no longer carries it.
        uint32_t channels = 4;
        // Serial of the decode whose completion may fill the slot; bumped by
        // every (re)load so an older in-flight decode is dropped.
        uint64_t                                        loadSerial = 0;
        std::vector<AssetManager::TextureReadyCallback> readyCallbacks;
    };

    AssetManager& _owner;

    std::unordered_map<std::string, TextureEntry> _entries;
    // Source spelling -> UUID/settings request keys. Path-based management
    // (reload/unload/getTextureByPath) must not reconstruct a UUID key from a
    // path: one source can own several effective-settings variants.
    std::unordered_map<std::string, std::vector<std::string>> _sourcePathToKeys;
    std::unordered_map<FName, std::string>                    _textureName2Key;
    // Handed out when no render backend exists; never cached or filled.
    AssetHandle<Texture> _unavailableSlot;

    // Keys whose single-texture decode is between submit and completion. Batch memory loads are a
    // separate queue (they resolve a whole texture table); both count as "still decoding", because a
    // capture that lands while either is non-empty records a scene state that never comes back.
    std::unordered_set<std::string> _pendingDecodeLoads;
    std::unordered_map<AssetManager::TextureBatchMemoryHandle, TaskHandle<AssetManager::TextureBatchMemory>>
        _pendingTextureBatchMemoryLoads;
    std::unordered_map<AssetManager::TextureBatchMemoryHandle, AssetManager::TextureBatchMemory>
        _readyTextureBatchMemory;
    AssetManager::TextureBatchMemoryHandle _nextTextureBatchMemoryHandle = 1;
    uint64_t                               _clearGeneration             = 0;
    uint64_t                               _nextLoadSerial              = 0;
    mutable std::mutex                     _mutex;

  public:
    /// Textures whose decode is still in flight, single-texture and batch-memory alike. A capture
    /// that lands while this is non-zero records a scene state that never comes back: a model
    /// resolves before its material's textures do, so the mesh is drawn with whatever the material
    /// held at that moment.
    [[nodiscard]] size_t pendingLoadCount() const;
    explicit AssetTextureManager(AssetManager& owner);

    void clear();

    AssetHandle<Texture> loadTexture(const AssetManager::TextureLoadRequest& request);
    void loadTextureBatch(const AssetManager::TextureBatchLoadRequest& request);
    AssetManager::TextureBatchMemoryHandle loadTextureBatchIntoMemory(
        const AssetManager::TextureBatchMemoryLoadRequest& request);
    bool consumeTextureBatchMemory(AssetManager::TextureBatchMemoryHandle handle,
                                   AssetManager::TextureBatchMemory&      outBatchMemory);
    std::shared_ptr<Texture> loadTextureSync(const std::string&               name,
                                             const std::string&               filepath,
                                             AssetManager::ETextureColorSpace colorSpace);

    /// Cache lookup by asset identity. The effective settings digest already
    /// contains color space and importer defaults; it is the only variant key.
    AssetHandle<Texture> findByIdentity(const AssetId& assetId, const std::string& effectiveSettingsHash) const;

    std::shared_ptr<Texture> getTextureByPath(const std::string& filepath) const;
    std::shared_ptr<Texture> getTextureByName(const std::string& name) const;
    bool isTextureLoaded(const std::string& filepath) const;
    bool isTextureLoadedByName(const std::string& name) const;
    void registerTexture(const std::string& name, const stdptr<Texture>& texture);

    bool isTextureLoadFailed(const std::string& filepath) const;

    size_t collectUnused(uint64_t frame);
    bool   unload(const std::string& filepath, uint64_t frame);
    /// Re-decode every variant of a source path into its existing slot.
    void   reload(const std::string& filepath);
    void   fillStats(AssetManager::CacheStats& stats) const;

  private:
    static std::string requestKey(const std::string& normalizedPath, AssetManager::ETextureColorSpace colorSpace);
    static std::string identityKey(const AssetId& assetId, const std::string& effectiveSettingsHash);

    // Submit an async decode for an existing entry; the completion fills its slot.
    void submitTextureLoad(const std::string& key, const std::string& filepath, AssetManager::ETextureColorSpace colorSpace);
    void completeTextureLoad(const std::string& key, uint64_t serial, AssetManager::TextureMemoryBlock decoded);
    std::shared_ptr<Texture> uploadTexture(const AssetManager::TextureMemoryBlock& decoded, const std::string& label);

    // Update the slot and hand the subscribers back for dispatch outside
    // the lock. A null texture marks the slot Failed. Caller holds _mutex.
    SlotUpdate updateSlotLocked(TextureEntry& entry, const std::shared_ptr<Texture>& texture);
    static void dispatchTextureCallbacks(std::vector<AssetManager::TextureReadyCallback> callbacks,
                                         const std::shared_ptr<Texture>&                 texture);
    static void dispatchSlotUpdate(SlotUpdate update, const std::shared_ptr<Texture>& texture);
};

} // namespace ya

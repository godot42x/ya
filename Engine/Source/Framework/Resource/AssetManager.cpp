#include "Resource/AssetManager.h"

#include "AssetRefInternal.h"
#include "Resource/Manager/AssetTextureManager.h"
#include "Resource/Manager/AssetDerivedManager.h"
#include "Resource/Core/Meta/AssetDecoder.h"
#include "Resource/Core/Meta/AssetRegistry.h"
#include "Core/Common/AssetTypeRegistry.h"

#include "Core/Profiling/Instrumentor.h"
#include "Core/Log.h"
#include "Core/System/VirtualFileSystem.h"
#include "Core/System/PathUtils.h"
#include "Core/Common/DeferredDeletionQueue.h"
#include "Core/Common/AssetRef.h"

#include <algorithm>
#include <cctype>
#include <filesystem>

namespace ya
{

namespace
{
std::function<void(std::function<void()>)> g_frameTaskSink;
}

void AssetManager::setFrameTaskSink(std::function<void(std::function<void()>)> sink)
{
    g_frameTaskSink = std::move(sink);
}

namespace
{
uint64_t getCurrentFrameIdx()
{
    return DeferredDeletionQueue::get().currentFrame();
}
} // namespace

AssetManager* AssetManager::get()
{
    static AssetManager instance;
    return &instance;
}

AssetManager::AssetManager()
    : _textureManager(std::make_unique<AssetTextureManager>(*this))
    , _derivedManager(std::make_unique<AssetDerivedManager>())
{
    installEngineAssetRefResolver();
}

size_t AssetManager::pendingTextureLoadCount() const
{
    return _textureManager ? _textureManager->pendingLoadCount() : 0;
}

AssetManager::~AssetManager()
{
    // Deliberately silent. This runs out of `__cxa_finalize` in every process that exits without
    // an app shutdown (the test binary, for one), and by then the logger's own static state may
    // be gone: its dead mutex threw `mutex lock failed` and turned a green run into SIGABRT.
    // The app releases the cached resources itself, before the device goes (AppLifecycle's
    // clearTextures / clearDerivedAssetSlots); what reaches here is only the empty shell and the
    // remaining members, which need no log line and no device.
}

std::string AssetManager::canonicalizeAssetPath(std::string path)
{
    return ya::canonicalizeAssetPath(std::move(path));
}

std::string AssetManager::normalizeAssetPath(std::string path)
{
    return canonicalizeAssetPath(std::move(path));
}

std::string AssetManager::normalizeScriptAssetPath(std::string_view path)
{
    if (path.empty()) {
        return {};
    }

    // A declared spelling owns its own slashes: std::filesystem::path collapses
    // the "://" mount separator and turns a mount into a relative directory.
    if (path.find("://") != std::string_view::npos) {
        std::string declared(path);
        std::replace(declared.begin(), declared.end(), '\\', '/');
        return normalizeAssetPath(std::move(declared));
    }

    auto normalizedString = path_utils::pathToGenericUtf8String(std::filesystem::path(std::string(path)).lexically_normal());
    std::replace(normalizedString.begin(), normalizedString.end(), '\\', '/');

    return normalizeAssetPath(std::move(normalizedString));
}

void AssetManager::clearCache()
{
    YA_PROFILE_FUNCTION_LOG();
    _derivedManager->clear();
    _textureManager->clear();
    for (IAssetStore* store : AssetTypeRegistry::get().stores()) {
        store->clear();
    }
    _metaCache.clear();

    YA_CORE_INFO("AssetManager cleared");
}

const AssetMeta& AssetManager::getOrLoadMeta(const std::string& assetPath)
{
    const std::string normalizedAssetPath = normalizeAssetPath(assetPath);
    {
        auto it = _metaCache.find(normalizedAssetPath);
        if (it != _metaCache.end()) {
            return it->second;
        }
    }

    const std::string metaPath = AssetMeta::metaPathFor(normalizedAssetPath);

    // ONE door. The sidecar is an asset like any other ("<asset>.ya-meta.json"), so the
    // VFS namespace answers whether it exists by reading it. Probing the host path first
    // gave the same question two answers, and the host one silently won whenever the
    // process happened to run from the project root.
    AssetMeta meta;
    std::string metaText;
    if (auto* vfs = VirtualFileSystem::get(); vfs != nullptr && vfs->isFileExists(metaPath) &&
                                                 vfs->readFileToString(metaPath, metaText)) {
        meta = AssetMeta::fromText(metaText, metaPath);
    }
    else {
        // Type comes from the asset-type registry (one registration per
        // kind), not from AssetMeta: the metadata layer stays format-agnostic
        // and each importer supplies its own defaults.
        std::string type = "unknown";
        if (const auto desc = AssetTypeRegistry::get().findByPath(normalizedAssetPath); desc.has_value()) {
            type = desc->name;
            std::transform(type.begin(), type.end(), type.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        }
        meta.type = std::move(type);

        YA_CORE_TRACE("AssetMeta: no sidecar for '{}', using default (type={})", normalizedAssetPath, meta.type);
    }

    auto [it, inserted] = _metaCache.emplace(normalizedAssetPath, std::move(meta));
    (void)inserted;
    return it->second;
}

const AssetMeta& AssetManager::reloadMeta(const std::string& assetPath)
{
    const std::string normalizedAssetPath = normalizeAssetPath(assetPath);
    _metaCache.erase(normalizedAssetPath);
    return getOrLoadMeta(normalizedAssetPath);
}

std::optional<AssetId> AssetManager::ensureAssetIdentity(const std::string& path, std::string& error)
{
    VirtualFileSystem* vfs = VirtualFileSystem::get();
    if (vfs == nullptr)
    {
        error = "no virtual file system is installed";
        return std::nullopt;
    }
    const std::filesystem::path host = vfs->translatePath(path);
    if (host.empty())
    {
        error = "path does not resolve through the mount table: " + path;
        return std::nullopt;
    }

    // A throwaway registry answers the one question this call has: does the
    // source have an identity, and if not, write one. The engine resolver's
    // registry is refreshed below so the new sidecar becomes visible.
    AssetRegistry registry;
    registry.setMountTable(vfs);
    if (!registry.ensureSidecarFor(host.string(), error))
    {
        return std::nullopt;
    }

    const IAssetRefResolver* resolver = getAssetRefResolver();
    if (resolver == nullptr)
    {
        error = "no asset-ref resolver is installed";
        return std::nullopt;
    }
    resolver->refresh();
    if (const std::optional<AssetId> id = resolver->uuidForPath(path))
    {
        return id;
    }
    error = "identity was written but the resolver cannot resolve it: " + path;
    return std::nullopt;
}

AssetSlotHandle AssetManager::acquireDerivedAssetSlot(const AssetRecord& record, type_index_t refType,
                                                       const std::string& sourcePath, bool bPackaged, std::string& error)
{
    return _derivedManager->acquire(record, refType, sourcePath, bPackaged, error);
}

void AssetManager::clearDerivedAssetSlots()
{
    _derivedManager->clear();
}

AssetTextureManager& AssetManager::textureManager()
{
    return *_textureManager;
}

const AssetTextureManager& AssetManager::textureManager() const
{
    return *_textureManager;
}


void AssetManager::dispatchToGameThread(std::function<void()> task)
{
    if (!task) {
        return;
    }

    if (g_frameTaskSink) {
        g_frameTaskSink(std::move(task));
        return;
    }

    task();
}

void AssetManager::noteAssetEpoch()
{
    ++_resourceVersionEpoch;
}

bool AssetManager::isTextureLoadFailed(const std::string& filepath) const
{
    return textureManager().isTextureLoadFailed(filepath);
}

size_t AssetManager::collectUnused()
{
    const uint64_t frame = getCurrentFrameIdx();
    size_t         released = 0;
    released += textureManager().collectUnused(frame);
    released += _derivedManager->collectUnused();
    for (IAssetStore* store : AssetTypeRegistry::get().stores()) {
        released += store->collectUnused();
    }

    if (released > 0) {
        YA_CORE_INFO("collectUnused: {} resources scheduled for deferred release", released);
    }

    return released;
}

void AssetManager::unload(const std::string& assetPath)
{
    const uint64_t frame    = getCurrentFrameIdx();
    const bool     bTexture = textureManager().unload(assetPath, frame);
    const bool     bDocument = AssetTypeRegistry::get().unloadPath(normalizeAssetPath(assetPath));
    const AssetMeta& meta     = getOrLoadMeta(assetPath);
    const bool       bDerived = !meta.uuid.isNil() && _derivedManager->forgetOwner(meta.uuid) > 0;
    if (!bTexture && !bDocument && !bDerived) {
        YA_CORE_WARN("unload: asset '{}' is not cached", assetPath);
    }
}

AssetManager::CacheStats AssetManager::getStats() const
{
    CacheStats stats;
    textureManager().fillStats(stats);
    stats.derivedSlotCount = _derivedManager->size();

    return stats;
}

void AssetManager::onMetaFileChanged(const std::string& metaPath)
{
    const std::string suffix = ".ya-meta.json";
    if (metaPath.size() <= suffix.size() || !metaPath.ends_with(suffix)) {
        YA_CORE_WARN("onMetaFileChanged: '{}' does not look like a .ya-meta.json file", metaPath);
        return;
    }

    std::string assetPath = metaPath.substr(0, metaPath.size() - suffix.size());

    AssetMeta oldMeta = getOrLoadMeta(assetPath);
    const AssetMeta& newMeta = reloadMeta(assetPath);

    if (oldMeta == newMeta) {
        YA_CORE_TRACE("onMetaFileChanged: meta unchanged for '{}'", assetPath);
        return;
    }

    YA_CORE_INFO("onMetaFileChanged: meta changed for '{}', reloading affected resources", assetPath);

    textureManager().reload(assetPath);
    AssetTypeRegistry::get().invalidatePath(normalizeAssetPath(assetPath));
    // Import settings changed: the owner's Derived generation is about to be
    // republished, so mark its cached generation stale for the next acquire.
    if (!newMeta.uuid.isNil()) {
        _derivedManager->refreshOwner(newMeta.uuid);
    }
}

void AssetManager::onAssetFileChanged(const std::string& assetPath)
{
    YA_CORE_INFO("onAssetFileChanged: '{}' changed, reloading", assetPath);

    _metaCache.erase(assetPath);

    const AssetMeta& meta = getOrLoadMeta(assetPath);
    textureManager().reload(assetPath);
    AssetTypeRegistry::get().invalidatePath(normalizeAssetPath(assetPath));
    // Source content changed: mark the owner's generation stale so the next
    // acquire reads the newly imported Derived generation.
    if (!meta.uuid.isNil()) {
        _derivedManager->refreshOwner(meta.uuid);
    }
}

std::shared_ptr<Texture> AssetManager::getTextureByPath(const std::string& filepath) const
{
    return textureManager().getTextureByPath(normalizeAssetPath(filepath));
}

std::shared_ptr<Texture> AssetManager::getTextureByName(const std::string& name) const
{
    return textureManager().getTextureByName(name);
}

bool AssetManager::isTextureLoaded(const std::string& filepath) const
{
    return textureManager().isTextureLoaded(normalizeAssetPath(filepath));
}

bool AssetManager::isTextureLoadedByName(const std::string& name) const
{
    return textureManager().isTextureLoadedByName(name);
}

void AssetManager::registerTexture(const std::string& name, const stdptr<Texture>& texture)
{
    textureManager().registerTexture(name, texture);
}

void AssetManager::invalidate(const std::string& filepath)
{
    const auto normalizedFilepath = normalizeAssetPath(filepath);
    _metaCache.erase(normalizedFilepath);
    textureManager().reload(normalizedFilepath);
    AssetTypeRegistry::get().invalidatePath(normalizedFilepath);
    const AssetMeta& meta = getOrLoadMeta(normalizedFilepath);
    if (!meta.uuid.isNil()) {
        _derivedManager->refreshOwner(meta.uuid);
    }
}

void AssetManager::clearTextures()
{
    textureManager().clear();
}


} // namespace ya

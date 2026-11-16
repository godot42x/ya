#include "Resource/AssetManager.h"

#include "Resource/Manager/AssetModelManager.h"
#include "Resource/Manager/AssetTextureManager.h"
#include "Resource/Core/Meta/AssetDecoder.h"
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
    , _modelManager(std::make_unique<AssetModelManager>(*this))
{
}

AssetManager::~AssetManager()
{
    YA_CORE_INFO("AssetManager destructor");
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
    _textureManager->clear();
    _modelManager->clear();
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

    std::string metaPath = AssetMeta::metaPathFor(normalizedAssetPath);

    AssetMeta meta;
    if (std::filesystem::exists(metaPath)) {
        meta = AssetMeta::loadFromFile(metaPath);
    }
    else {
        auto* vfs = VirtualFileSystem::get();
        auto translatedPath = vfs->translatePath(metaPath).string();
        if (std::filesystem::exists(translatedPath)) {
            meta = AssetMeta::loadFromFile(translatedPath);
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

AssetTextureManager& AssetManager::textureManager()
{
    return *_textureManager;
}

const AssetTextureManager& AssetManager::textureManager() const
{
    return *_textureManager;
}

AssetModelManager& AssetManager::modelManager()
{
    return *_modelManager;
}

const AssetModelManager& AssetManager::modelManager() const
{
    return *_modelManager;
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
    released += modelManager().collectUnused(frame);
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
    const bool     bModel   = modelManager().unload(assetPath, frame);
    const bool     bDocument = AssetTypeRegistry::get().unloadPath(normalizeAssetPath(assetPath));
    if (!bTexture && !bModel && !bDocument) {
        YA_CORE_WARN("unload: asset '{}' is not cached", assetPath);
    }
}

AssetManager::CacheStats AssetManager::getStats() const
{
    CacheStats stats;
    textureManager().fillStats(stats);
    modelManager().fillStats(stats);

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
    if (newMeta.type == "model") {
        modelManager().evictCachedAsset(assetPath, getCurrentFrameIdx());
        loadModel(ModelLoadRequest{.filepath = assetPath, .name = {}, .onReady = {}});
    }
}

void AssetManager::onAssetFileChanged(const std::string& assetPath)
{
    YA_CORE_INFO("onAssetFileChanged: '{}' changed, reloading", assetPath);

    _metaCache.erase(assetPath);

    const AssetMeta& meta = getOrLoadMeta(assetPath);
    textureManager().reload(assetPath);
    AssetTypeRegistry::get().invalidatePath(normalizeAssetPath(assetPath));
    if (meta.type == "model") {
        modelManager().evictCachedAsset(assetPath, getCurrentFrameIdx());
        loadModel(ModelLoadRequest{.filepath = assetPath, .name = {}, .onReady = {}});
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
    modelManager().evictCachedAsset(normalizedFilepath, getCurrentFrameIdx());
    AssetTypeRegistry::get().invalidatePath(normalizedFilepath);
}

void AssetManager::clearTextures()
{
    textureManager().clear();
}

namespace
{

AssetSlotHandle decodeModel(const FAssetDecodeRequest& request)
{
    if (request.record == nullptr) {
        return {};
    }
    AssetManager* manager = AssetManager::get();
    if (manager == nullptr) {
        return {};
    }
    return manager->loadModel(
        AssetManager::ModelLoadRequest{.filepath = request.payloadPath.string()});
}

struct ModelDecoderRegistrar
{
    ModelDecoderRegistrar()
    {
        // Model has no Derived importer before P7; the generic resolver falls
        // back to the type decoder and this loader owns the transition.
        AssetDecoderRegistry::get().registerTypeDecoder("Model", &decodeModel);
    }
};

ModelDecoderRegistrar g_modelDecoderRegistrar;

} // namespace

} // namespace ya

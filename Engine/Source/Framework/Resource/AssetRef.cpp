#include "Core/Common/AssetRef.h"
#include "Core/Common/AssetTypeRegistry.h"
#include "Core/Common/Sha256.h"
#include "Resource/AssetManager.h"
#include "Resource/Core/Meta/AssetDecoder.h"
#include "Resource/Core/Meta/AssetRegistry.h"
#include "Resource/Core/Meta/DerivedCache.h"
#include "Core/System/VirtualFileSystem.h"
#include "Core/Log.h"
#include "Core/TypeIndex.h"
#include "RHI/Core/Texture.h"
#include "Resource/Mesh.h"
#include "Resource/Model.h"

#include <algorithm>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace ya
{

// ============================================================================
// Engine asset-ref resolver.
//
// All path knowledge lives here: refs hold only an AssetId, and this resolver
// maps id <-> current path through an AssetRegistry built by scanning the
// mounted content roots (lazily, on first query). It then delegates to the
// existing path-based AssetManager loaders.
// ============================================================================

namespace
{

struct EngineAssetRefResolver final : IAssetRefResolver
{
    AssetSlotHandle acquire(type_index_t refType, const AssetId& id) const override
    {
        const auto path = pathForUuid(id);
        if (!path) {
            return {};
        }
        AssetManager* manager = AssetManager::get();
        const std::optional<AssetTypeDesc> desc = AssetTypeRegistry::get().findByRefType(refType);
        if (!desc) {
            return {};
        }
        if (desc->store != nullptr) {
            return desc->store->acquireErased(*path);
        }
        if (manager == nullptr) {
            return {};
        }
        if (desc->resourceType == type_index_v<Texture>) {
            std::string payloadPath;
            std::string settingsHash;
            const bool resolved = resolveTexturePayload(id, *path, payloadPath, settingsHash);
            AssetManager::TextureLoadRequest request;
            request.filepath              = resolved ? std::move(payloadPath) : std::string{};
            request.assetId               = id;
            request.effectiveSettingsHash = std::move(settingsHash);
            return manager->loadTexture(request);
        }
        if (desc->resourceType == type_index_v<Model>) {
            return manager->loadModel(AssetManager::ModelLoadRequest{.filepath = *path});
        }
        return {};
    }

    std::optional<std::string> pathForUuid(const AssetId& id) const override
    {
        ensureScanned();
        const auto hostPath = _registry.pathForUuid(id);
        if (!hostPath) {
            return std::nullopt;
        }
        return canonicalizeAssetPath(*hostPath);
    }

    std::optional<AssetId> uuidForPath(const std::string& path) const override
    {
        ensureScanned();
        const std::string canonical = canonicalizeAssetPath(path);
        if (const auto* vfs = VirtualFileSystem::get()) {
            const std::filesystem::path host = vfs->translatePath(canonical);
            if (const auto id = _registry.uuidForPath(host.string())) {
                return id;
            }
        }
        return _registry.uuidForPath(canonical);
    }

  private:
    bool resolveTexturePayload(const AssetId& id, const std::string& sourcePath, std::string& payloadPath,
                               std::string& settingsHash) const
    {
        const AssetRecord* record = _registry.findByUuid(id);
        if (record == nullptr) {
            YA_CORE_ERROR("AssetRef: no registry record for texture {}", id.toString());
            return false;
        }
        settingsHash = record->meta.settingsHash();
        if (_registry.isPackaged()) {
            payloadPath = sourcePath;
            return true;
        }

        DerivedCache cache;
        FDerivedCurrent current;
        FDerivedManifest manifest;
        std::string error;
        if (!cache.loadManifest(id, current, manifest, error)) {
            YA_CORE_ERROR("AssetRef: texture '{}' has no usable Derived generation ({}). "
                          "Run './ya asset import --all' before launching the development runtime.",
                          id.toString(), error);
            return false;
        }
        const auto product = manifest.products.find(id.toString());
        if (product == manifest.products.end()) {
            YA_CORE_ERROR("AssetRef: texture '{}' Derived manifest has no product for this asset. "
                          "Run './ya asset import --all'.",
                          id.toString());
            return false;
        }
        std::filesystem::path productFile;
        bool                  bSource = false;
        if (!cache.productPath(id, current, product->second, productFile, bSource, error)) {
            YA_CORE_ERROR("AssetRef: texture '{}' Derived product is unavailable ({}). "
                          "Run './ya asset import --all'.",
                          id.toString(), error);
            return false;
        }
        if (bSource) {
            std::string digestError;
            const std::string actual = sha256::prefixed(sha256::digestFile(record->sourcePath, digestError));
            bool matched = false;
            for (const FDerivedInput& input : manifest.inputs) {
                if (input.sha256 == actual) {
                    matched = true;
                    break;
                }
            }
            if (!matched) {
                YA_CORE_ERROR("AssetRef: texture '{}' has a stale Derived generation (source changed). "
                              "Run './ya asset import --all'.",
                              id.toString());
                return false;
            }
        }
        const AssetDecoder* decoder = AssetDecoderRegistry::get().find(product->second.format);
        if (decoder == nullptr) {
            YA_CORE_ERROR("AssetRef: no decoder registered for Derived format '{}' (texture '{}').",
                          product->second.format, id.toString());
            return false;
        }
        const std::filesystem::path input = bSource ? std::filesystem::path(record->sourcePath) : productFile;
        if (!(*decoder)(product->second, input, productFile, error)) {
            YA_CORE_ERROR("AssetRef: texture '{}' Derived decoder failed: {}", id.toString(), error);
            return false;
        }
        payloadPath = productFile.string();
        return true;
    }

    void ensureScanned() const
    {
        std::lock_guard<std::mutex> lock(_mutex);

        // Packaged mode: the executable's sibling Assets/manifest.json is the
        // whole catalog. There is no directory scan and no fallback to the
        // development checkout, even if the caller's cwd is a repository.
        if (auto* vfs = VirtualFileSystem::get()) {
            if (const ya::FMountPoint* engineMount = vfs->getMountPoint(kEngineMountName)) {
                const std::filesystem::path packageRoot = engineMount->root.parent_path();
                const std::filesystem::path manifest    = packageRoot / "Assets" / "manifest.json";
                std::error_code             ec;
                if (std::filesystem::is_regular_file(manifest, ec) && !ec) {
                    const std::string signature = "manifest:" + manifest.string();
                    if (_scanned && _scannedRoots.size() == 1 && _scannedRoots.front() == signature) {
                        return;
                    }
                    vfs->setPackageRoot(packageRoot);
                    _registry.clear();
                    std::string error;
                    if (!_registry.loadFromManifest(manifest.string(), packageRoot.string(), error)) {
                        YA_CORE_ERROR("AssetRegistry: packaged manifest load failed: {}", error);
                    }
                    _scannedRoots = {signature};
                    _scanned      = true;
                    return;
                }
            }
        }

        // Mounts change at runtime (an editor opens a project after startup), so
        // the registry is rebuilt whenever the mounted content roots differ
        // from the set we last scanned; a one-shot latch would freeze an empty
        // scan performed before the project was mounted.
        std::vector<std::string> roots;
        if (const auto* vfs = VirtualFileSystem::get()) {
            // Runtime and tooling share AssetRegistry::scanProject: content roots are
            // ProjectContent and Engine/Content, never the whole Engine tree. The
            // project .ya-meta tree is part of the same scan.
            std::vector<std::string> contentRoots;
            if (const ya::FMountPoint* mount = vfs->getMountPoint(kProjectContentMountName)) {
                std::error_code ec;
                if (std::filesystem::is_directory(mount->root, ec)) {
                    contentRoots.push_back(mount->root.string());
                }
            }
            if (const ya::FMountPoint* mount = vfs->getMountPoint(kEngineMountName)) {
                const std::filesystem::path engineContent = (mount->root / "Content").lexically_normal();
                std::error_code ec;
                if (std::filesystem::is_directory(engineContent, ec) && !ec &&
                    std::find(contentRoots.begin(), contentRoots.end(), engineContent.string()) == contentRoots.end()) {
                    contentRoots.push_back(engineContent.string());
                }
            }
            roots = contentRoots;
            if (const auto* project = vfs->getMountPoint(kProjectMountName)) {
                const std::filesystem::path external = vfs->translatePath(ya::FPaths::ProjectDir().child(".ya-meta"));
                if (!external.empty()) {
                    roots.push_back("external:" + external.string());
                }
                (void)project;
            }
        }
        if (_scanned && roots == _scannedRoots) {
            return;
        }
        _registry.clear();
        if (const auto* vfs = VirtualFileSystem::get()) {
            _registry.scanProject(*vfs);
        }
        _scannedRoots = std::move(roots);
        _scanned      = true;
    }

    mutable std::mutex              _mutex;
    mutable bool                    _scanned = false;
    mutable std::vector<std::string> _scannedRoots;
    mutable AssetRegistry           _registry;
};

struct ResolverRegistrar
{
    ResolverRegistrar()
    {
        setAssetRefResolver(&impl);
    }

    EngineAssetRefResolver impl;
};

ResolverRegistrar g_assetRefResolverRegistrar;

} // namespace

} // namespace ya

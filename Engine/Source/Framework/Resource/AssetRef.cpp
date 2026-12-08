#include "Core/Common/AssetRef.h"
#include "Core/Common/AssetTypeRegistry.h"
#include "Core/Profiling/Instrumentor.h"
#include "Resource/AssetManager.h"
#include "AssetRefInternal.h"
#include "Resource/Core/Meta/AssetRegistry.h"
#include "Resource/Core/Meta/AssetSlotSource.h"
#include "Core/System/VirtualFileSystem.h"
#include "Core/Log.h"

#include <algorithm>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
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
  private:
    mutable std::mutex               _mutex;
    mutable bool                     _scanned = false;
    mutable std::vector<std::string> _scannedRoots;
    mutable AssetRegistry            _registry;

  public:
    AssetSlotHandle acquire(type_index_t refType, const AssetId& id) const override
    {
        std::optional<std::string> path;
        {
            YA_PROFILE_SCOPE("AssetRefResolver::pathForUuid");
            path = pathForUuid(id);
        }
        if (!path) {
            return {};
        }
        const AssetRecord* record = nullptr;
        {
            YA_PROFILE_SCOPE("AssetRefResolver::findByUuid");
            record = _registry.findByUuid(id);
        }
        if (record == nullptr) {
            return {};
        }
        const std::optional<AssetTypeDesc> desc = AssetTypeRegistry::get().findByRefType(refType);
        if (!desc) {
            return {};
        }
        // Only top-level native documents are stored by source path. A glTF
        // material/prefab subasset lives in its owner's Derived generation and
        // must go through the format decoder, not the document store.
        if (desc->isDocument && desc->store != nullptr && record->ownerUuid.isNil()) {
            return desc->store->acquireErased(*path);
        }
        if (desc->runtimeSource != nullptr) {
            std::string      error;
            AssetSlotHandle slot =
                desc->runtimeSource->acquire(*record, *path, _registry.isPackaged(), error);
            if (!slot) {
                YA_CORE_ERROR("AssetRef: cannot acquire '{}': {}", id.toString(), error);
            }
            return slot;
        }
        // A derived subasset has no store and no runtime source of its own;
        // the manager owns the identity table so every ref to one identity
        // reads the same slot instead of decoding the product again.
        std::string      error;
        AssetSlotHandle  slot;
        {
            YA_PROFILE_SCOPE("AssetRefResolver::decode");
            slot = AssetManager::get()->acquireDerivedAssetSlot(*record, refType, *path, _registry.isPackaged(),
                                                                error);
        }
        if (!slot) {
            YA_CORE_ERROR("AssetRef: cannot decode '{}': {}", id.toString(), error);
            return {};
        }
        return slot;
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
        const std::size_t suffix    = canonical.rfind('#');
        const auto*       vfs       = VirtualFileSystem::get();
        if (suffix != std::string::npos && suffix + 1 < canonical.size()) {
            const std::string baseSpelling = canonical.substr(0, suffix);
            const std::string label        = canonical.substr(suffix + 1);
            const std::string hostBase =
                vfs != nullptr ? vfs->translatePath(baseSpelling).string() : baseSpelling;
            std::optional<AssetId> owner = _registry.uuidForPath(hostBase);
            if (!owner && hostBase != baseSpelling) {
                owner = _registry.uuidForPath(baseSpelling);
            }
            if (owner) {
                for (const AssetRecord& record : _registry.records()) {
                    if (record.ownerUuid == *owner && record.subassetLabel == label) {
                        return record.uuid;
                    }
                }
            }
            return std::nullopt;
        }
        if (vfs != nullptr) {
            const std::filesystem::path host = vfs->translatePath(canonical);
            if (const auto id = _registry.uuidForPath(host.string())) {
                return id;
            }
        }
        return _registry.uuidForPath(canonical);
    }

    void refresh() const override
    {
        std::lock_guard<std::mutex> lock(_mutex);
        _scanned = false;
        _scannedRoots.clear();
        // Catalog refresh: forget derived slots so a just-written product is
        // re-decoded; slots still held by refs keep living until they drop.
        AssetManager::get()->clearDerivedAssetSlots();
    }

  private:
    void ensureScanned() const
    {
        YA_PROFILE_SCOPE("AssetRefResolver::ensureScanned");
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
};

} // namespace

void installEngineAssetRefResolver()
{
    static EngineAssetRefResolver resolver;
    static std::once_flag      once;
    std::call_once(once, [] { setAssetRefResolver(&resolver); });
}

} // namespace ya

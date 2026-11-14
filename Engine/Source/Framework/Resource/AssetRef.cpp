#include "Core/Common/AssetRef.h"
#include "Core/Common/AssetTypeRegistry.h"
#include "Resource/AssetManager.h"
#include "Resource/Core/Meta/AssetRegistry.h"
#include "Core/System/VirtualFileSystem.h"
#include "Core/Log.h"
#include "Core/TypeIndex.h"
#include "RHI/Core/Texture.h"
#include "Resource/Mesh.h"
#include "Resource/Model.h"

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
            return manager->loadTexture(AssetManager::TextureLoadRequest{.filepath = *path});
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
    void ensureScanned() const
    {
        std::lock_guard<std::mutex> lock(_mutex);

        // Mounts change at runtime (an editor opens a project after startup), so
        // the registry is rebuilt whenever the mounted content roots differ
        // from the set we last scanned; a one-shot latch would freeze an empty
        // scan performed before the project was mounted.
        std::vector<std::string> roots;
        if (const auto* vfs = VirtualFileSystem::get()) {
            // The scanned roots are the two mounts the runtime registered, the same
            // table the tools resolve through: `ProjectContent` is the content root,
            // `Engine` is the workspace engine directory.
            for (const std::string_view name : {kProjectContentMountName, kEngineMountName}) {
                if (const ya::FMountPoint* mount = vfs->getMountPoint(name)) {
                    std::error_code ec;
                    if (std::filesystem::is_directory(mount->root, ec)) {
                        roots.push_back(mount->root.string());
                    }
                }
            }
        }
        if (_scanned && roots == _scannedRoots) {
            return;
        }
        _registry.clear();
        if (!roots.empty()) {
            _registry.scanRoots(roots);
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

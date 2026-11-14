#include "Core/Common/AssetRef.h"

#include "Core/Common/AssetRefJson.h"
#include "Core/Common/AssetTypeRegistry.h"

#include "Core/Log.h"
#include "Core/System/VirtualFileSystem.h"
#include "Core/TypeIndex.h"

#include <algorithm>
#include <filesystem>
#include <stdexcept>
#include <vector>

namespace ya
{

// ============================================================================
// Canonical asset path (shared by AssetRef and the resource layer; the
// resource layer's AssetManager::normalizeAssetPath forwards here).
// ============================================================================

std::string canonicalizeAssetPath(std::string path)
{
    if (path.empty())
    {
        return path;
    }

    std::replace(path.begin(), path.end(), '\\', '/');

    VirtualFileSystem* vfs = VirtualFileSystem::get();

    // Already a declaration: the table owns the canonical form, and a broken spelling is
    // reported in its readable form. Never run a filesystem normalisation over it —
    // `path("Engine://x")` collapses `//` to `/`, which is exactly the wrong form.
    if (const auto separator = path.find("://"); separator != std::string::npos) {
        if (vfs != nullptr) {
            const FSpellingResolution resolution = vfs->resolveSpelling(path);
            if (resolution.issue == ESpellingIssue::None) {
                return resolution.path.toString();
            }
            if (resolution.issue == ESpellingIssue::Malformed) {
                return resolution.corrected;
            }
        }
        return path;
    }

    path = std::filesystem::path(path).lexically_normal().generic_string();
    if (vfs == nullptr) {
        return path;
    }

    // A disk path becomes the spelling of the deepest mount that contains it; nothing here
    // knows about prefixes — this repository has no released format to stay compatible with.
    const std::string        mounted    = vfs->toVfsPath(path);
    const FSpellingResolution resolution = vfs->resolveSpelling(mounted);
    return resolution.issue == ESpellingIssue::None ? resolution.path.toString() : mounted;
}

// ============================================================================
// Asset-ref resolver registration (Core keeps the slot; the resource layer
// installs the engine implementation at static-init time).
// ============================================================================

namespace
{
const IAssetRefResolver* g_assetRefResolver = nullptr;
}

const IAssetRefResolver* getAssetRefResolver()
{
    return g_assetRefResolver;
}

void setAssetRefResolver(const IAssetRefResolver* resolver)
{
    g_assetRefResolver = resolver;
}

// ============================================================================
// AssetRefBase
// ============================================================================

std::string AssetRefBase::normalizePath(std::string path)
{
    return canonicalizeAssetPath(std::move(path));
}

void AssetRefBase::assignPath(const std::string &path)
{
    _hint = normalizePath(path);
    _uuid = AssetId{};
    if (path.empty()) {
        return;
    }
    if (const auto *resolver = getAssetRefResolver()) {
        if (const auto id = resolver->uuidForPath(_hint)) {
            _uuid = *id;
            return;
        }
        YA_CORE_WARN("AssetRef path '{}' has no identity: the resolver did not recognise the declaration", _hint);
        return;
    }
    YA_CORE_WARN("AssetRef path '{}' has no identity: no IAssetRefResolver is installed", _hint);
}

std::string AssetRefBase::getPath() const
{
    // A ref can carry a declaration that no resolver can resolve yet (offline
    // reads, a path outside every mount). Keep the hint as the display path so
    // the reference still names what it was declared as.
    if (_uuid.isNil()) {
        return _hint;
    }
    if (const auto *resolver = getAssetRefResolver()) {
        if (const auto path = resolver->pathForUuid(_uuid)) {
            return *path;
        }
    }
    return _hint;
}

void AssetRefBase::setPath(const std::string &path)
{
    assignPath(path);
    rebind();
}

// ============================================================================
// TextureRef / ModelRef / MeshRef
//
// The concrete ref types live in Core (GUI and scene code reference them),
// so their vtables and state transitions must resolve without the resource
// layer. Actual loading is delegated to the installed asset-ref resolver.
// ============================================================================

bool isAssetRefType(type_index_t typeIndex)
{
    return AssetTypeRegistry::get().findByRefType(typeIndex).has_value();
}

namespace
{
thread_local bool     g_collectingAssetRefTypes = false;
uint64_t              g_collectedClassVersion   = 0;
} // namespace

void ensureAssetRefTypesRegistered()
{
    ClassRegistry& classRegistry = ClassRegistry::instance();
    if (g_collectingAssetRefTypes || classRegistry.version() == g_collectedClassVersion) {
        return;
    }

    g_collectingAssetRefTypes = true;
    g_collectedClassVersion   = classRegistry.version();

    std::vector<Class*> refClasses;
    classRegistry.forEachClass([&refClasses, &classRegistry](Class& cls) {
        if (cls.typeIndex == type_index_v<AssetRefBase>) {
            return;
        }
        if (!classRegistry.isDerivedFrom(cls.typeIndex, type_index_v<AssetRefBase>)) {
            return;
        }
        refClasses.push_back(&cls);
    });

    for (Class* cls : refClasses) {
        if (AssetTypeRegistry::get().hasRefType(cls->typeIndex)) {
            continue;
        }

        void* instance = nullptr;
        try {
            instance = cls->createInstance();
        }
        catch (const std::exception& error) {
            YA_CORE_WARN("AssetRef type '{}' cannot declare its descriptor: {}", cls->name, error.what());
            continue;
        }

        AssetTypeDesc desc = static_cast<AssetRefBase*>(instance)->assetTypeDesc();
        cls->destroyInstance(instance);
        desc.refType = cls->typeIndex;
        AssetTypeRegistry::get().registerType(std::move(desc));
        registerAssetRefJsonFacetNow(cls->typeIndex);
    }

    g_collectingAssetRefTypes = false;
}

} // namespace ya

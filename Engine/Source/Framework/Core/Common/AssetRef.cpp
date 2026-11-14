#include "Core/Common/AssetRef.h"

#include "Core/Common/AssetTypeRegistry.h"

#include "Core/Log.h"
#include "Core/System/VirtualFileSystem.h"
#include "Core/TypeIndex.h"

#include <algorithm>
#include <filesystem>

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
                return resolution.canonical;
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
    return resolution.issue == ESpellingIssue::None ? resolution.canonical : mounted;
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

struct BuiltinAssetTypeRegistration
{
    BuiltinAssetTypeRegistration()
    {
        AssetTypeRegistry::get().registerType(AssetTypeDesc{
            .name         = "Texture",
            .displayName  = "Select Texture",
            .extensions   = {".png", ".jpg", ".jpeg", ".tga", ".bmp", ".dds", ".hdr", ".ktx", ".ktx2"},
            .refType      = ya::type_index_v<TextureRef>,
            .resourceType = ya::type_index_v<Texture>,
            .store        = nullptr,
        });
        AssetTypeRegistry::get().registerType(AssetTypeDesc{
            .name         = "Model",
            .displayName  = "Select Model",
            .extensions   = {".obj", ".fbx", ".gltf", ".glb", ".dae"},
            .refType      = ya::type_index_v<ModelRef>,
            .resourceType = ya::type_index_v<Model>,
            .store        = nullptr,
        });
        AssetTypeRegistry::get().registerType(AssetTypeDesc{
            .name         = "Mesh",
            .displayName  = "Select Model",
            .extensions   = {".obj", ".fbx", ".gltf", ".glb", ".dae"},
            .refType      = ya::type_index_v<MeshRef>,
            .resourceType = ya::type_index_v<Mesh>,
            .store        = nullptr,
        });
    }
};

const BuiltinAssetTypeRegistration g_builtinAssetTypes;

} // namespace

void TextureRef::rebind()
{
    _handle.reset();
    if (_path.empty()) {
        return;
    }
    if (const auto* resolver = getAssetRefResolver()) {
        _handle = resolver->acquireTexture(_path);
    }
}

EAssetResolveState TextureRef::getResolveState() const
{
    if (_path.empty()) {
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

void ModelRef::rebind()
{
    _handle.reset();
    if (_path.empty()) {
        return;
    }
    if (const auto* resolver = getAssetRefResolver()) {
        _handle = resolver->acquireModel(_path);
    }
}

EAssetResolveState ModelRef::getResolveState() const
{
    if (_path.empty()) {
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

EAssetResolveState MeshRef::getResolveState() const
{
    // Meshes are not standalone assets (see MeshRef::_handle): a path-bearing
    // MeshRef has nothing to load from and reads as Failed.
    return _path.empty() ? EAssetResolveState::Empty : EAssetResolveState::Failed;
}

} // namespace ya

#pragma once

#include "Core/Common/AssetRef.h"
#include "Core/Common/AssetTypeRegistry.h"

#include <memory>
#include <string>

namespace ya
{

// Typed asset reference to a synchronously-loaded document asset (e.g.
// SpriteAnimationSet, Tileset). Holds only the AssetId + hint via AssetRefBase;
// the slot is acquired from the document store through the resolver-provided
// current path. Concrete refs stay thin reflected types so scene files keep
// their type names.
template <typename T>
struct AssetRef : AssetRefBase
{
    AssetHandle<T> _handle;

    AssetRef() = default;
    explicit AssetRef(const std::string& path) : AssetRefBase(path) { rebind(); }

    T*                 get() const { return isLoaded() ? _handle->resource.get() : nullptr; }
    std::shared_ptr<T> getShared() const { return isLoaded() ? _handle->resource : nullptr; }
    bool               isLoaded() const { return _handle && _handle->state == EAssetSlotState::Ready; }

    EAssetResolveState getResolveState() const override
    {
        if (_uuid.isNil()) {
            return EAssetResolveState::Empty;
        }
        if (!_handle) {
            return EAssetResolveState::Failed;
        }
        switch (_handle->state) {
        case EAssetSlotState::Ready:
            return EAssetResolveState::Ready;
        case EAssetSlotState::Loading:
        case EAssetSlotState::Failed:
            break;
        }
        return EAssetResolveState::Failed;
    }

    void rebind() override
    {
        _handle.reset();
        if (_uuid.isNil()) {
            return;
        }
        const auto* resolver = getAssetRefResolver();
        if (!resolver) {
            return;
        }
        const auto path = resolver->pathForUuid(_uuid);
        if (!path) {
            return;
        }
        if (IDocumentAssetStore<T>* documentStore = AssetTypeRegistry::get().store<T>()) {
            _handle = documentStore->acquire(*path);
        }
    }
};

} // namespace ya

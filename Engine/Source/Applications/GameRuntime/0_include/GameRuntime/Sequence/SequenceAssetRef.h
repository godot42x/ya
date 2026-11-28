#pragma once

#include "Core/Common/AssetRef.h"

namespace ya
{

/// The sequence document type (GameRuntime/Sequence reads it; the editor plays it
/// against the scene it is showing). It carries no resource slot: the sequence tab
/// owns the document, so this ref is the registry row that lets a picker filter on
/// the extension and the editor's opener table key by type.
struct YA_GAME_RUNTIME_API SequenceAssetRef : public AssetRefBase
{
    YA_REFLECT_BEGIN(SequenceAssetRef, AssetRefBase)
    YA_REFLECT_END()
    YA_REFLECT_COPIES_AS_VALUE()

    /// Nothing to bind: a sequence document is queued to its tab, not loaded into
    /// an asset slot. Required by the base class, and a no-op on purpose.
    void rebind() override {}

    [[nodiscard]] AssetTypeDesc assetTypeDesc() const override
    {
        return AssetTypeDesc{
            .name        = "Sequence",
            .displayName = "Select Sequence",
            // asset-type-waiver: this declaration IS the registry row for .sequence.json
            .extensions  = {".sequence.json"},
            .refType     = type_index_v<SequenceAssetRef>,
        };
    }
};

} // namespace ya

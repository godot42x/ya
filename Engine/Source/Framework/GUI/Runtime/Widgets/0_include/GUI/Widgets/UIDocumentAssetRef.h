#pragma once

#include "Core/Common/AssetRef.h"
#include "GUI/Widgets/UIDocumentStore.h"

namespace ya
{

/// The Game UI authoring document type (UIDocumentStore's files). The extension is
/// read from the store, so the type row and the store that opens the files cannot
/// drift into two different spellings.
struct YA_GUI_API UIDocumentAssetRef : public AssetRefBase
{
    YA_REFLECT_BEGIN(UIDocumentAssetRef, AssetRefBase)
    YA_REFLECT_END()
    YA_REFLECT_COPIES_AS_VALUE()

    /// Nothing to bind: a UI document is resolved by UIDocumentStore, not by an
    /// asset slot. Required by the base class, and a no-op on purpose.
    void rebind() override {}

    [[nodiscard]] AssetTypeDesc assetTypeDesc() const override
    {
        return AssetTypeDesc{
            .name        = "UIDocument",
            .displayName = "Select UI Document",
            .extensions  = {std::string(UIDocumentStore::kFileExtension)},
            // Authored document the UI runtime reads at run time; its producer
            // proves the widget and asset references it names.
            .packing     = EAssetPacking::Shippable,
            .refType     = type_index_v<UIDocumentAssetRef>,
        };
    }
};

} // namespace ya

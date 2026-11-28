#include "GUI/Widgets/UIDocumentAssetRef.h"

// The reflection block in the header registers the "UIDocument" row with
// AssetTypeRegistry, and a reflected type is only registered where a translation
// unit includes it. This one anchors the row in the module that owns the UI
// document store, so the editor's opener table and pickers see .yaui.json as a
// type without declaring it again.

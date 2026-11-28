#include "Resource/Import/ModelSourceAssetRef.h"

// The reflection block in the header is what registers the "ModelSource" row with
// AssetTypeRegistry, and a reflected type is only registered where a translation
// unit includes it. This anchor puts the row in the module that owns the model
// importers, so ya-asset, the editor and the tests see the source formats without
// declaring them again.

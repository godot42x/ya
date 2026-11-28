#include "Scene/Serialization/SceneAssetRef.h"

// The reflection block in the header registers the "Scene" row with
// AssetTypeRegistry, and a reflected type is only registered where a translation
// unit includes it. This one anchors the row in the module that owns the scene
// document format, so the editor, a picker or the asset tool sees .scene.json as a
// type without declaring it again.

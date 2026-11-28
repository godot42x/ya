#include "GameRuntime/Sequence/SequenceAssetRef.h"

// The reflection block in the header registers the "Sequence" row with
// AssetTypeRegistry, and a reflected type is only registered where a translation
// unit includes it. This one anchors the row in the module that reads sequence
// documents, so the editor sees .sequence.json as a type without declaring it again.

#include "Audio/AudioAssetRef.h"

// The reflection block in the header is what registers the "Audio" row with
// AssetTypeRegistry, and a type is only registered where a translation unit includes
// it. This one anchors the row in the module that owns the decoder, so an editor, a
// picker or a scene read sees audio as a type without having to declare it again.

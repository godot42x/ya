#include "Script/Lua/LuaScriptAssetRef.h"

// The reflection block in the header is what registers the "LuaScript" row with
// AssetTypeRegistry, and a reflected type is only registered where a translation
// unit includes it. This one anchors the row in the module that owns the Lua
// backend, so an editor, a picker or a test sees .lua as a type without declaring
// it again.

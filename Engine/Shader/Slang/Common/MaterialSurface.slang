#pragma once

// Document-side alpha modes, declared once for every material family. A
// document, an importer and the inspector speak the same vocabulary; the
// families' parameter blocks reference this enum instead of carrying a copy,
// so a new mode or a value change cannot drift between them.
//
// The reflector reports an enum-typed UBO field as its int32 scalar, so the
// parameter table still writes an offset-writable Int row. The name<->value
// table the generator emits is what turns a document spelling into that int
// instead of silently mapping an unknown spelling to OPAQUE.
[YaMaterialEnum]
enum EAlphaMode : int
{
    OPAQUE = 0,
    MASK   = 1,
    BLEND  = 2,
};

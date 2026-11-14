#pragma once

// Compatibility include: the generic AssetRef<T> now lives with AssetRefBase
// and the resolver interface, so the concrete refs can be declared in one
// translation-unit-visible header. Kept because existing callers include this
// path for the document-ref template.

#include "Core/Common/AssetRef.h"

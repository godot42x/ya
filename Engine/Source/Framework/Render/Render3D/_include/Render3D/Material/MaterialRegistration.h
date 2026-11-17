#pragma once

#include "Core/Api.h"

namespace ya
{

/// Registers the builtin material families: the Resource/Core parameter
/// tables that document parsing needs, and the Render3D constructors that
/// turn a family name into a concrete material.
YA_RENDER_3D_API void registerBuiltinMaterials();

} // namespace ya

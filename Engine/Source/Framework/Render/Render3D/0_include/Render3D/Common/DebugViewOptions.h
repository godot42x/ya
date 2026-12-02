#pragma once

#include "Render3D/Pipelines/DebugPrimitives.h"

namespace ya::debug_view_options
{

inline constexpr const char* kPrimitivesEnabled    = "debug.primitives.enabled";
inline constexpr const char* kPrimitivesDepthTest  = "debug.primitives.depthTest";
inline constexpr const char* kPrimitivesDrawLines  = "debug.primitives.drawLines";
inline constexpr const char* kPrimitivesDrawShapes = "debug.primitives.drawShapes";
inline constexpr const char* kNormalsEnabled       = "debug.normals.enabled";
inline constexpr const char* kNormalsStatic        = "debug.normals.static";
inline constexpr const char* kNormalsSkinned       = "debug.normals.skinned";
inline constexpr const char* kNormalsOnlySelected  = "debug.normals.onlySelected";
inline constexpr const char* kNormalsColorByNormal = "debug.normals.colorByDirection";
inline constexpr const char* kNormalsMaxMeshes     = "debug.normals.maxMeshes";
inline constexpr const char* kNormalsLengthScale   = "debug.normals.lengthScale";

/// Returns \p base with every persisted debug field replaced by its stored value, or by the
/// settings type's own default when the key is absent. The selection is not persisted.
[[nodiscard]] YA_RENDER_3D_API DebugPrimitives::SettingsSnapshot load(
    DebugPrimitives::SettingsSnapshot base = {});

/// Writes one field to the document this type reads. Returns false for an unknown key, so a
/// caller cannot silently store a value nothing will ever load.
YA_RENDER_3D_API bool store(const char* key, bool value);
YA_RENDER_3D_API bool store(const char* key, float value);

} // namespace ya::debug_view_options

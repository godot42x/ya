#pragma once

#include "Render3D/Pipelines/DebugPrimitives.h"

namespace ya
{

/// The debug view's persisted options. One loader and one writer pair for the whole set: the panel
/// and the editor's startup push both go through here, so a field the panel can change cannot be
/// forgotten by the other writer.
namespace debug_view_options
{

inline constexpr const char* kPrimitivesEnabled     = "debug.primitives.enabled";
inline constexpr const char* kPrimitivesDepthTest   = "debug.primitives.depthTest";
inline constexpr const char* kPrimitivesDrawLines   = "debug.primitives.drawLines";
inline constexpr const char* kPrimitivesDrawShapes  = "debug.primitives.drawShapes";
inline constexpr const char* kNormalsEnabled        = "debug.normals.enabled";
inline constexpr const char* kNormalsStatic         = "debug.normals.static";
inline constexpr const char* kNormalsSkinned        = "debug.normals.skinned";
inline constexpr const char* kNormalsOnlySelected   = "debug.normals.onlySelected";
inline constexpr const char* kNormalsColorByNormal  = "debug.normals.colorByDirection";
inline constexpr const char* kNormalsMaxMeshes      = "debug.normals.maxMeshes";
inline constexpr const char* kNormalsLengthScale    = "debug.normals.lengthScale";

/// Returns \p base with every persisted debug field replaced by its stored value, or by the
/// settings type's own default when the key is absent. The selection itself is not persisted.
[[nodiscard]] DebugPrimitives::SettingsSnapshot load(DebugPrimitives::SettingsSnapshot base = {});

void store(const char* key, bool value);
void store(const char* key, float value);

} // namespace debug_view_options
} // namespace ya

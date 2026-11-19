#pragma once

#include "Core/Api.h"
#include "Render3D/Common/FogSettings.h"

#include <string_view>

namespace ya::fog_settings
{

/// Runtime config keys, one namespace for the whole effect. The settings struct
/// is the single source of truth: this header is how a project points at a
/// different fog, not a second place to store it.
inline constexpr std::string_view kEnabledKey       = "render.atmosphere.fog.enabled";
inline constexpr std::string_view kColorKey         = "render.atmosphere.fog.color";
inline constexpr std::string_view kDensityKey       = "render.atmosphere.fog.density";
inline constexpr std::string_view kStartDistanceKey = "render.atmosphere.fog.startDistance";
inline constexpr std::string_view kHeightFalloffKey = "render.atmosphere.fog.heightFalloff";
inline constexpr std::string_view kBaseHeightKey    = "render.atmosphere.fog.baseHeight";

/// Read the fog from the runtime config document, falling back per key to the
/// values passed in. Absent keys are not an error (that is the default-off case);
/// a key that is present but unreadable is reported once and keeps the fallback.
[[nodiscard]] YA_RENDER_3D_API FogSettings loadRuntimeSettings(const FogSettings& fallback);

/// Write the settings back, so a project can persist what the editor produced.
YA_RENDER_3D_API void saveRuntimeSettings(const FogSettings& settings);

} // namespace ya::fog_settings
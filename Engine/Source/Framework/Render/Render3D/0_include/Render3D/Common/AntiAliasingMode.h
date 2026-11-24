#pragma once

#include "Core/Api.h"
#include "Core/Reflection/Reflection.h"

#include <cstdint>
#include <string_view>

namespace ya
{

/// The one anti-aliasing mode a pipeline runs.
///
/// The engine used to have two independent switches -- FXAA on the postprocessing
/// state and TAA on the deferred settings -- which could both be true. Running
/// both is not a look, it is a policy mistake: FXAA after a temporally resolved
/// image only blurs what the resolve just cleaned. One enum is the truth, and
/// each stage derives its own on/off from it:
///
///   * TAA stage enabled   <=> mode == TAA
///   * FXAA pass appended  <=> mode == FXAA
///
/// The FXAA *parameters* (subpixel / edge threshold) stay on
/// `PostProcessingState` -- they are tuning, not a second switch.
enum class EAntiAliasing : uint8_t
{
    Off = 0,
    FXAA,
    TAA,
};

} // namespace ya

// The names live in the reflection registry, not in a switch next to the enum:
// config, automation and the editor all read the same spelling, and a new value
// is one line here instead of three tables that can disagree.
YA_REFLECT_ENUM_BEGIN(ya::EAntiAliasing)
YA_REFLECT_ENUM_VALUE_NAMED(Off, "off")
YA_REFLECT_ENUM_VALUE_NAMED(FXAA, "fxaa")
YA_REFLECT_ENUM_VALUE_NAMED(TAA, "taa")
YA_REFLECT_ENUM_END()

namespace ya::aa_settings
{

/// Runtime config key for the mode. The two switches it replaced
/// (`render.postprocess.fxaa.enabled`, `render.deferred.taa.enabled`) are read
/// only as a fallback when this key is absent.
inline constexpr std::string_view kRuntimeConfigKey = "render.antialiasing";

/// Read the mode from the runtime config document.
///
/// New key wins. When it is absent the two legacy switches are mapped, reporting
/// each mapping once; both on is normalized to TAA (the stronger claim) with one
/// WARN, because running both was only ever reachable by mistake. An unknown
/// new-key value is an ERROR and Off -- never a guess.
[[nodiscard]] YA_RENDER_3D_API EAntiAliasing loadRuntimeSetting(EAntiAliasing baseline);

/// Write the mode. Only the new key is written: the legacy switches stay where
/// they are, unread, so a downgrade cannot resurrect a contradiction.
YA_RENDER_3D_API void saveRuntimeSetting(EAntiAliasing mode);

} // namespace ya::aa_settings


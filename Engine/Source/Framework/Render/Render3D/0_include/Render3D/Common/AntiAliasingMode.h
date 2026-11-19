#pragma once

#include "Core/Api.h"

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

[[nodiscard]] constexpr const char* toString(EAntiAliasing mode)
{
    switch (mode)
    {
    case EAntiAliasing::Off: return "off";
    case EAntiAliasing::FXAA: return "fxaa";
    case EAntiAliasing::TAA: return "taa";
    }
    return "off";
}

/// Parse a mode name ("off" / "fxaa" / "taa", case-insensitive). False leaves
/// `out` untouched: an unknown string is the caller's to report, not to guess.
[[nodiscard]] inline bool tryParseAntiAliasing(std::string_view text, EAntiAliasing& out)
{
    const auto equalsIgnoreCase = [](std::string_view value, std::string_view expected)
    {
        if (value.size() != expected.size())
        {
            return false;
        }
        for (size_t index = 0; index < value.size(); ++index)
        {
            const char left  = value[index] >= 'A' && value[index] <= 'Z' ? static_cast<char>(value[index] - 'A' + 'a') : value[index];
            if (left != expected[index])
            {
                return false;
            }
        }
        return true;
    };
    if (equalsIgnoreCase(text, "off"))
    {
        out = EAntiAliasing::Off;
        return true;
    }
    if (equalsIgnoreCase(text, "fxaa"))
    {
        out = EAntiAliasing::FXAA;
        return true;
    }
    if (equalsIgnoreCase(text, "taa"))
    {
        out = EAntiAliasing::TAA;
        return true;
    }
    return false;
}

namespace aa_settings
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

} // namespace aa_settings

} // namespace ya

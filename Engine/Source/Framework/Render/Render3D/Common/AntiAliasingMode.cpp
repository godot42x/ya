#include "Render3D/Common/AntiAliasingMode.h"

#include "Core/Reflection/EnumText.h"

#include "Core/Config/ConfigManager.h"
#include "Core/Log.h"

#include <string>

namespace ya::aa_settings
{

namespace
{

constexpr const char* RUNTIME_CONFIG_DOCUMENT = "runtime";
/// The two switches this mode replaced. Read, never written.
constexpr const char* LEGACY_FXAA_KEY = "render.postprocess.fxaa.enabled";
constexpr const char* LEGACY_TAA_KEY  = "render.deferred.taa.enabled";
/// The spelling R-01 shipped its own persisted switch under (a settings key, not
/// a config document path). A file written by that version still has it, and it
/// means the same thing: TAA on.
constexpr const char* LEGACY_TAA_CAMEL_KEY = "render.deferred.taaEnabled";

/// "Report it once" for the mapping decisions: a frame path may ask several
/// times, a human only needs to read it once.
bool& mappedReported()
{
    static bool bReported = false;
    return bReported;
}

bool& conflictReported()
{
    static bool bReported = false;
    return bReported;
}

} // namespace

EAntiAliasing loadRuntimeSetting(EAntiAliasing baseline)
{
    auto& config = ConfigManager::get();

    std::string text;
    if (config.tryGet<std::string>(RUNTIME_CONFIG_DOCUMENT, std::string(kRuntimeConfigKey), text) &&
        !text.empty())
    {
        EAntiAliasing parsed = EAntiAliasing::Off;
        if (ya::reflection::tryEnumFromText(text, parsed))
        {
            return parsed;
        }
        // A value nobody can act on is not a mode: say so and run Off. Guessing
        // would hide the typo behind a picture that merely looks plausible.
        YA_CORE_ERROR("[AA] unknown {} value '{}'; running Off", std::string(kRuntimeConfigKey), text);
        return EAntiAliasing::Off;
    }

    // No new key: this config predates the mode. Map the two switches it has.
    bool       bFxaa       = false;
    bool       bTaa        = false;
    bool       bTaaCamel   = false;
    const bool bHasFxaa    = config.tryGet<bool>(RUNTIME_CONFIG_DOCUMENT, LEGACY_FXAA_KEY, bFxaa) && bFxaa;
    const bool bHasTaaKey  = config.tryGet<bool>(RUNTIME_CONFIG_DOCUMENT, LEGACY_TAA_KEY, bTaa) && bTaa;
    const bool bHasTaaCamel = config.tryGet<bool>(RUNTIME_CONFIG_DOCUMENT, LEGACY_TAA_CAMEL_KEY, bTaaCamel) && bTaaCamel;
    const bool  bHasTaa    = bHasTaaKey || bHasTaaCamel;
    const char* taaKey     = bHasTaaCamel ? LEGACY_TAA_CAMEL_KEY : LEGACY_TAA_KEY;

    if (bHasFxaa && bHasTaa)
    {
        if (!conflictReported())
        {
            conflictReported() = true;
            YA_CORE_WARN("[AA] both {} and {} are enabled; running TAA only (the two were never "
                         "meant to compose)",
                         LEGACY_FXAA_KEY,
                         taaKey);
        }
        return EAntiAliasing::TAA;
    }
    if (bHasTaa || bHasFxaa)
    {
        const EAntiAliasing mapped = bHasTaa ? EAntiAliasing::TAA : EAntiAliasing::FXAA;
        if (!mappedReported())
        {
            mappedReported() = true;
            YA_CORE_INFO("[AA] no {} setting; mapped the legacy {} to '{}'",
                         std::string(kRuntimeConfigKey),
                         bHasTaa ? taaKey : LEGACY_FXAA_KEY,
                         std::string(ya::reflection::enumText(mapped)));
        }
        return mapped;
    }

    return baseline;
}

void saveRuntimeSetting(EAntiAliasing mode)
{
    auto& config = ConfigManager::get();
    ConfigManager::Editor(RUNTIME_CONFIG_DOCUMENT)
        .set(std::string(kRuntimeConfigKey), std::string(ya::reflection::enumText(mode)));
    config.flushDocument(RUNTIME_CONFIG_DOCUMENT);
}

} // namespace ya::aa_settings

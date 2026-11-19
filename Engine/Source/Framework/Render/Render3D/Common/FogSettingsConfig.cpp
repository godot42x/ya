#include "Render3D/Common/FogSettingsConfig.h"

#include "Core/Config/ConfigManager.h"
#include "Core/Log.h"

#include <algorithm>
#include <string>
#include <vector>

namespace ya::fog_settings
{

namespace
{

constexpr const char* RUNTIME_CONFIG_DOCUMENT = "runtime";

} // namespace

FogSettings loadRuntimeSettings(const FogSettings& fallback)
{
    FogSettings fog = fallback;
    auto&       config = ConfigManager::get();

    fog.bEnabled      = config.getOr<bool>(RUNTIME_CONFIG_DOCUMENT, std::string(kEnabledKey), fog.bEnabled);
    // The colour is one key holding [r, g, b]: three keys would let a project
    // write half a colour, and a JSON array is how the document already stores
    // vectors.
    const std::vector<float> defaultColor{fog.color.r, fog.color.g, fog.color.b};
    const auto               storedColor = config.getOr<std::vector<float>>(
        RUNTIME_CONFIG_DOCUMENT, std::string(kColorKey), defaultColor);
    if (storedColor.size() == 3u) {
        fog.color = glm::vec3(storedColor[0], storedColor[1], storedColor[2]);
    }
    else {
        YA_CORE_WARN("Fog: render.atmosphere.fog.color is not three numbers; keeping the current colour");
    }
    fog.density       = std::max(0.0f, config.getOr<float>(RUNTIME_CONFIG_DOCUMENT, std::string(kDensityKey), fog.density));
    fog.startDistance = std::max(0.0f, config.getOr<float>(RUNTIME_CONFIG_DOCUMENT, std::string(kStartDistanceKey), fog.startDistance));
    fog.heightFalloff = std::max(0.0f, config.getOr<float>(RUNTIME_CONFIG_DOCUMENT, std::string(kHeightFalloffKey), fog.heightFalloff));
    fog.baseHeight    = config.getOr<float>(RUNTIME_CONFIG_DOCUMENT, std::string(kBaseHeightKey), fog.baseHeight);

    // A colour outside [0,1] is not a tonemapping problem to hide here, but a
    // negative density or start would make the fog non-monotonic, which the
    // whole distance argument rests on.
    if (fog.density < 0.0f || fog.startDistance < 0.0f) {
        YA_CORE_WARN("Fog: negative density or start distance in the runtime config; clamped");
    }
    return fog;
}

void saveRuntimeSettings(const FogSettings& settings)
{
    auto& config = ConfigManager::get();
    config.set(RUNTIME_CONFIG_DOCUMENT, std::string(kEnabledKey), settings.bEnabled);
    config.set(RUNTIME_CONFIG_DOCUMENT,
               std::string(kColorKey),
               std::vector<float>{settings.color.r, settings.color.g, settings.color.b});
    config.set(RUNTIME_CONFIG_DOCUMENT, std::string(kDensityKey), settings.density);
    config.set(RUNTIME_CONFIG_DOCUMENT, std::string(kStartDistanceKey), settings.startDistance);
    config.set(RUNTIME_CONFIG_DOCUMENT, std::string(kHeightFalloffKey), settings.heightFalloff);
    config.set(RUNTIME_CONFIG_DOCUMENT, std::string(kBaseHeightKey), settings.baseHeight);
}

} // namespace ya::fog_settings
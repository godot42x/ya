#include "Render3D/Common/DebugViewOptions.h"

#include "Core/Config/ConfigManager.h"

#include <cmath>
#include <cstring>

namespace ya::debug_view_options
{
namespace
{

constexpr const char* kDocument = "editor";

template <typename T>
T loadKey(const char* key, const T& fallback)
{
    return ConfigManager::get().getOr<T>(kDocument, key, fallback);
}

bool isFloatKey(const char* key)
{
    return std::strcmp(key, kNormalsLengthScale) == 0 || std::strcmp(key, kNormalsMaxMeshes) == 0;
}

} // namespace

DebugPrimitives::SettingsSnapshot load(DebugPrimitives::SettingsSnapshot base)
{
    const DebugPrimitives::SettingsSnapshot defaults{};

    base.bEnabled                 = loadKey(kPrimitivesEnabled, defaults.bEnabled);
    base.bDepthTest               = loadKey(kPrimitivesDepthTest, defaults.bDepthTest);
    base.bDrawLines               = loadKey(kPrimitivesDrawLines, defaults.bDrawLines);
    base.bDrawShapes              = loadKey(kPrimitivesDrawShapes, defaults.bDrawShapes);
    base.bDrawMeshNormals         = loadKey(kNormalsEnabled, defaults.bDrawMeshNormals);
    base.bNormalLinesStatic       = loadKey(kNormalsStatic, defaults.bNormalLinesStatic);
    base.bNormalLinesSkinned      = loadKey(kNormalsSkinned, defaults.bNormalLinesSkinned);
    base.bNormalLinesOnlySelected = loadKey(kNormalsOnlySelected, defaults.bNormalLinesOnlySelected);
    base.bNormalLinesColorByNormal =
        loadKey(kNormalsColorByNormal, defaults.bNormalLinesColorByNormal);
    base.normalLinesLengthScale = loadKey(kNormalsLengthScale, defaults.normalLinesLengthScale);
    const float meshes =
        loadKey(kNormalsMaxMeshes, static_cast<float>(defaults.normalLinesMaxMeshes));
    base.normalLinesMaxMeshes = static_cast<uint32_t>(std::lround(meshes));
    return base;
}

bool store(const char* key, bool value)
{
    static constexpr const char* kBoolKeys[] = {
        kPrimitivesEnabled, kPrimitivesDepthTest, kPrimitivesDrawLines, kPrimitivesDrawShapes,
        kNormalsEnabled,    kNormalsStatic,       kNormalsSkinned,      kNormalsOnlySelected,
        kNormalsColorByNormal,
    };
    for (const char* known : kBoolKeys) {
        if (std::strcmp(key, known) != 0) {
            continue;
        }
        ConfigManager::Editor(kDocument).set(key, value).flush();
        return true;
    }
    return false;
}

bool store(const char* key, float value)
{
    if (!isFloatKey(key)) {
        return false;
    }
    ConfigManager::Editor(kDocument).set(key, value).flush();
    return true;
}

} // namespace ya::debug_view_options

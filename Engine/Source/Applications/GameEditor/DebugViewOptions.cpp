#include "GameEditor/DebugViewOptions.h"

#include "Core/Config/ConfigManager.h"

#include <cmath>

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
    base.normalLinesLengthScale =
        loadKey(kNormalsLengthScale, defaults.normalLinesLengthScale);
    const float meshes = loadKey(kNormalsMaxMeshes, static_cast<float>(defaults.normalLinesMaxMeshes));
    base.normalLinesMaxMeshes = static_cast<uint32_t>(std::lround(meshes));
    return base;
}

void store(const char* key, bool value)
{
    ConfigManager::Editor(kDocument).set(key, value).flush();
}

void store(const char* key, float value)
{
    ConfigManager::Editor(kDocument).set(key, value).flush();
}

} // namespace ya::debug_view_options

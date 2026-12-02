#include "GameEditor/UI/Sections/RuntimeDebugPrimitivesSection.h"

#include "Core/Config/ConfigManager.h"
#include "GameRuntime/App.h"
#include "GUI/Declarative/Build.h"
#include "GUI/Widgets/Controls/CheckBox.h"
#include "GUI/Widgets/Controls/DragFloat.h"
#include "GUI/Widgets/Controls/Text.h"
#include "Render3D/Services/DebugRenderSystem.h"

#include <cmath>
#include <format>
#include <utility>

namespace ya
{

namespace
{

/// One config document for the editor's own view options; the section owns the debug.* keys in it.
constexpr const char* kConfigDocument = "editor";

template <typename T>
T loadSetting(const char* key, const T& fallback)
{
    return ConfigManager::get().getOr<T>(kConfigDocument, key, fallback);
}

template <typename T>
void persistSetting(const char* key, const T& value)
{
    ConfigManager::Editor(kConfigDocument).set(key, value).flush();
}

std::shared_ptr<UIDragFloat> makeDebugDrag(const char* key, const char* label, float minValue, float maxValue, float speed)
{
    auto control = std::make_shared<UIDragFloat>(key);
    control->_min   = minValue;
    control->_max   = maxValue;
    control->_speed = speed;
    auto text       = std::make_shared<UIText>(std::string(key) + "Label");
    text->setText(label);
    control->addDetachedChild(text);
    return control;
}

std::shared_ptr<UICheckBox> makeDebugSwitch(const char* key, const char* label)
{
    auto control = std::make_shared<UICheckBox>(key);
    auto text    = std::make_shared<UIText>(std::string(key) + "Label");
    text->setText(label);
    control->addDetachedChild(text);
    return control;
}

} // namespace

RuntimeDebugPrimitivesSection::RuntimeDebugPrimitivesSection(std::string name)
    : UICompoundWidget(std::move(name), "panel")
{
}

void RuntimeDebugPrimitivesSection::construct()
{
    _counts = ui::text("RuntimeDebugCounts").share();
    _enabled = makeDebugSwitch("RuntimeDebugEnabled", "Enabled");
    _depth = makeDebugSwitch("RuntimeDebugDepth", "Depth Test");
    _lines = makeDebugSwitch("RuntimeDebugLines", "Draw Lines");
    _shapes = makeDebugSwitch("RuntimeDebugShapes", "Draw Shapes");
    _normals = makeDebugSwitch("RuntimeDebugNormals", "Mesh Normals");
    _normalsStatic = makeDebugSwitch("RuntimeDebugNormalsStatic", "Normals: Static Meshes");
    _normalsSkinned = makeDebugSwitch("RuntimeDebugNormalsSkinned", "Normals: Skinned Meshes");
    _normalsOnlySelected = makeDebugSwitch("RuntimeDebugNormalsOnlySelected", "Normals: Selected Only");
    _normalsColorByNormal = makeDebugSwitch("RuntimeDebugNormalsColorByNormal", "Normals: Colour By Direction");
    // The range is what the pass can honour: below one mesh the view is empty, and a line longer
    // than a fifth of the mesh radius stops reading as a normal.
    _normalsMaxMeshes = makeDebugDrag("RuntimeDebugNormalsMaxMeshes", "Normals: Max Meshes", 1.0f, 512.0f, 1.0f);
    _normalsLengthScale =
        makeDebugDrag("RuntimeDebugNormalsLengthScale", "Normals: Length", 0.005f, 0.5f, 0.002f);

    auto rows = ui::column("RuntimeDebugRows")
                    .setSpacing(3.0f)
                    .child(_enabled)
                    .child(_depth)
                    .child(_lines)
                    .child(_shapes)
                    .child(_normals)
                    .child(_normalsStatic)
                    .child(_normalsSkinned)
                    .child(_normalsOnlySelected)
                    .child(_normalsColorByNormal)
                    .child(_normalsMaxMeshes)
                    .child(_normalsLengthScale)
                    .child(_counts);
    addDetachedChild(rows.release());

    // One writer for the four switches: each reads the current settings, changes
    // its own field, and requests them back. The settings travel as values --
    // the section never holds a renderer service reference.
    //
    // The handler does not capture the control it is installed on: a shared_ptr
    // in the control's own callback keeps the widget alive through its own
    // member, so the reference count never reaches zero and closing the section
    // leaks the switch (and its label child) instead of freeing it. The value
    // arrives as the callback argument -- UICheckBox::toggle publishes _bChecked
    // after committing it -- so the bind needs no handle back to the sender.
    // One writer for every switch: each reads the current settings, changes its own field,
    // requests them back, and persists the choice so the next editor session starts where this one
    // ended. The settings travel as values -- the section never holds a renderer service reference.
    const auto bindSwitch = [](const std::shared_ptr<UICheckBox>& control, const char* key, auto&& apply)
    {
        control->_onChanged = [apply = std::forward<decltype(apply)>(apply), key](bool bChecked)
        {
            persistSetting(key, bChecked);
            auto* app = App::get();
            if (!app) {
                return;
            }
            auto& renderServices = app->getRenderServices();
            if (!renderServices.hasRenderRuntime()) {
                return;
            }
            auto settings = renderServices.getDebugRenderSettings();
            apply(settings, bChecked);
            renderServices.requestDebugRenderSettings(settings);
        };
    };

    bindSwitch(_enabled, "debug.primitives.enabled", [](auto& settings, bool value) { settings.bEnabled = value; });
    bindSwitch(_depth, "debug.primitives.depthTest", [](auto& settings, bool value) { settings.bDepthTest = value; });
    bindSwitch(_lines, "debug.primitives.drawLines", [](auto& settings, bool value) { settings.bDrawLines = value; });
    bindSwitch(_shapes, "debug.primitives.drawShapes", [](auto& settings, bool value) { settings.bDrawShapes = value; });
    // The normal view is a render option, not a primitive: the pass draws the frame's meshes on the
    // GPU, and these five switches only decide which of them it visits.
    bindSwitch(_normals, "debug.normals.enabled", [](auto& settings, bool value) { settings.bDrawMeshNormals = value; });
    bindSwitch(_normalsStatic, "debug.normals.static", [](auto& settings, bool value) { settings.bNormalLinesStatic = value; });
    bindSwitch(_normalsSkinned, "debug.normals.skinned", [](auto& settings, bool value) { settings.bNormalLinesSkinned = value; });
    bindSwitch(_normalsOnlySelected, "debug.normals.onlySelected", [](auto& settings, bool value) { settings.bNormalLinesOnlySelected = value; });
    bindSwitch(_normalsColorByNormal, "debug.normals.colorByDirection", [](auto& settings, bool value) { settings.bNormalLinesColorByNormal = value; });
    const auto bindDrag = [](const std::shared_ptr<UIDragFloat>& control, const char* key, auto&& apply)
    {
        control->_onValueChanged = [apply = std::forward<decltype(apply)>(apply), key](float value)
        {
            persistSetting(key, value);
            auto* app = App::get();
            if (app == nullptr) {
                return;
            }
            auto& renderServices = app->getRenderServices();
            if (!renderServices.hasRenderRuntime()) {
                return;
            }
            auto settings = renderServices.getDebugRenderSettings();
            apply(settings, value);
            renderServices.requestDebugRenderSettings(settings);
        };
    };

    bindDrag(_normalsMaxMeshes, "debug.normals.maxMeshes", [](auto& settings, float value) {
        const auto meshes = static_cast<uint32_t>(std::lround(value));
        settings.normalLinesMaxMeshes = meshes == 0u ? 1u : meshes;
    });
    bindDrag(_normalsLengthScale, "debug.normals.lengthScale", [](auto& settings, float value) {
        settings.normalLinesLengthScale = value;
    });

    // The persisted values are the starting state, not just a memory of the last click: a session
    // that restarts with the normal view on must draw it without anyone opening this panel.
    const bool bEnabled = loadSetting("debug.primitives.enabled", true);
    const bool bDepthTest = loadSetting("debug.primitives.depthTest", true);
    const bool bDrawLines = loadSetting("debug.primitives.drawLines", true);
    const bool bDrawShapes = loadSetting("debug.primitives.drawShapes", true);
    const bool bNormals = loadSetting("debug.normals.enabled", false);
    const bool bNormalsStatic = loadSetting("debug.normals.static", true);
    const bool bNormalsSkinned = loadSetting("debug.normals.skinned", true);
    const bool bNormalsOnlySelected = loadSetting("debug.normals.onlySelected", true);
    const bool bNormalsColorByNormal = loadSetting("debug.normals.colorByDirection", true);    const float normalsMaxMeshes = loadSetting("debug.normals.maxMeshes", 64.0f);
    const float normalsLengthScale = loadSetting("debug.normals.lengthScale", 0.05f);

    _enabled->setChecked(bEnabled);
    _depth->setChecked(bDepthTest);
    _lines->setChecked(bDrawLines);
    _shapes->setChecked(bDrawShapes);
    _normals->setChecked(bNormals);
    _normalsStatic->setChecked(bNormalsStatic);
    _normalsSkinned->setChecked(bNormalsSkinned);
    _normalsOnlySelected->setChecked(bNormalsOnlySelected);
    _normalsColorByNormal->setChecked(bNormalsColorByNormal);    _normalsMaxMeshes->setValue(normalsMaxMeshes, false);
    _normalsLengthScale->setValue(normalsLengthScale, false);

    if (auto* app = App::get()) {
        auto& renderServices = app->getRenderServices();
        if (renderServices.hasRenderRuntime()) {
            auto settings = renderServices.getDebugRenderSettings();
            settings.bEnabled = bEnabled;
            settings.bDepthTest = bDepthTest;
            settings.bDrawLines = bDrawLines;
            settings.bDrawShapes = bDrawShapes;
            settings.bDrawMeshNormals = bNormals;
            settings.bNormalLinesStatic = bNormalsStatic;
            settings.bNormalLinesSkinned = bNormalsSkinned;
            settings.bNormalLinesOnlySelected = bNormalsOnlySelected;
            settings.bNormalLinesColorByNormal = bNormalsColorByNormal;            settings.normalLinesMaxMeshes =
                normalsMaxMeshes < 1.0f ? 1u : static_cast<uint32_t>(std::lround(normalsMaxMeshes));
            settings.normalLinesLengthScale = normalsLengthScale;
            renderServices.requestDebugRenderSettings(settings);
        }
    }
}

void RuntimeDebugPrimitivesSection::sync(const App* app)
{
    if (!_counts || !_enabled || !_depth || !_lines || !_shapes || !_normals || !_normalsStatic ||
        !_normalsSkinned || !_normalsOnlySelected || !_normalsColorByNormal || !_normalsMaxMeshes ||
        !_normalsLengthScale || !app) {
        return;
    }

    auto& renderServices = app->getRenderServices();
    if (!renderServices.hasRenderRuntime()) {
        _counts->setText("Debug primitives unavailable");
        return;
    }

    const auto settings = renderServices.getDebugRenderSettings();
    _enabled->setChecked(settings.bEnabled);
    _depth->setChecked(settings.bDepthTest);
    _lines->setChecked(settings.bDrawLines);
    _shapes->setChecked(settings.bDrawShapes);
    _normals->setChecked(settings.bDrawMeshNormals);
    _normalsStatic->setChecked(settings.bNormalLinesStatic);
    _normalsSkinned->setChecked(settings.bNormalLinesSkinned);
    _normalsOnlySelected->setChecked(settings.bNormalLinesOnlySelected);
    _normalsColorByNormal->setChecked(settings.bNormalLinesColorByNormal);    _normalsMaxMeshes->setValue(static_cast<float>(settings.normalLinesMaxMeshes), false);
    _normalsLengthScale->setValue(settings.normalLinesLengthScale, false);
    _counts->setText(std::format("Pending {} lines / {} shapes | Frame {} / {} | Immediate {} / {}",
                                 settings.pendingLineCount,
                                 settings.pendingShapeCount,
                                 settings.frameLineCount,
                                 settings.frameShapeCount,
                                 settings.immediateLineCount,
                                 settings.immediateShapeCount));
}

} // namespace ya

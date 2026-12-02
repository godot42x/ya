#include "GameEditor/UI/Sections/RuntimeDebugPrimitivesSection.h"
#include "Render3D/Common/DebugViewOptions.h"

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
    debug_view_options::store(key, value);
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
    // The range is what the pass can honour: the line is a fraction of the distance to it, so
    // 0.05 already spans about 4% of the viewport height and 0.2 is a long spike.
    _normalsMaxMeshes = makeDebugDrag("RuntimeDebugNormalsMaxMeshes", "Normals: Max Meshes", 1.0f, 512.0f, 1.0f);
    _normalsLengthScale =
        makeDebugDrag("RuntimeDebugNormalsLengthScale", "Normals: Length", 0.005f, 0.2f, 0.002f);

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

    bindSwitch(_enabled, debug_view_options::kPrimitivesEnabled, [](auto& settings, bool value) { settings.bEnabled = value; });
    bindSwitch(_depth, debug_view_options::kPrimitivesDepthTest, [](auto& settings, bool value) { settings.bDepthTest = value; });
    bindSwitch(_lines, debug_view_options::kPrimitivesDrawLines, [](auto& settings, bool value) { settings.bDrawLines = value; });
    bindSwitch(_shapes, debug_view_options::kPrimitivesDrawShapes, [](auto& settings, bool value) { settings.bDrawShapes = value; });
    // The normal view is a render option, not a primitive: the pass draws the frame's meshes on the
    // GPU, and these five switches only decide which of them it visits.
    bindSwitch(_normals, debug_view_options::kNormalsEnabled, [](auto& settings, bool value) { settings.bDrawMeshNormals = value; });
    bindSwitch(_normalsStatic, debug_view_options::kNormalsStatic, [](auto& settings, bool value) { settings.bNormalLinesStatic = value; });
    bindSwitch(_normalsSkinned, debug_view_options::kNormalsSkinned, [](auto& settings, bool value) { settings.bNormalLinesSkinned = value; });
    bindSwitch(_normalsOnlySelected, debug_view_options::kNormalsOnlySelected, [](auto& settings, bool value) { settings.bNormalLinesOnlySelected = value; });
    bindSwitch(_normalsColorByNormal, debug_view_options::kNormalsColorByNormal, [](auto& settings, bool value) { settings.bNormalLinesColorByNormal = value; });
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

    bindDrag(_normalsMaxMeshes, debug_view_options::kNormalsMaxMeshes, [](auto& settings, float value) {
        const auto meshes = static_cast<uint32_t>(std::lround(value));
        settings.normalLinesMaxMeshes = meshes == 0u ? 1u : meshes;
    });
    bindDrag(_normalsLengthScale, debug_view_options::kNormalsLengthScale, [](auto& settings, float value) {
        settings.normalLinesLengthScale = value;
    });

    // The persisted values are the starting state, not just a memory of the last click: a session
    // that restarts with the normal view on must draw it without anyone opening this panel. They
    // come from one loader, so the panel and the editor startup push cannot drift apart.
    const DebugPrimitives::SettingsSnapshot persisted = debug_view_options::load();

    _enabled->setChecked(persisted.bEnabled);
    _depth->setChecked(persisted.bDepthTest);
    _lines->setChecked(persisted.bDrawLines);
    _shapes->setChecked(persisted.bDrawShapes);
    _normals->setChecked(persisted.bDrawMeshNormals);
    _normalsStatic->setChecked(persisted.bNormalLinesStatic);
    _normalsSkinned->setChecked(persisted.bNormalLinesSkinned);
    _normalsOnlySelected->setChecked(persisted.bNormalLinesOnlySelected);
    _normalsColorByNormal->setChecked(persisted.bNormalLinesColorByNormal);
    _normalsMaxMeshes->setValue(static_cast<float>(persisted.normalLinesMaxMeshes), false);
    _normalsLengthScale->setValue(persisted.normalLinesLengthScale, false);
    if (auto* app = App::get()) {
        auto& renderServices = app->getRenderServices();
        if (renderServices.hasRenderRuntime()) {
            renderServices.requestDebugRenderSettings(
                debug_view_options::load(renderServices.getDebugRenderSettings()));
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

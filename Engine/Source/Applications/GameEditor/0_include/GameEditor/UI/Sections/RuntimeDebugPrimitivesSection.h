#pragma once

#include "GUI/Widgets/CompoundWidget.h"

#include <memory>
#include <string>

namespace ya
{

struct App;
struct UIText;
struct UICheckBox;
struct UIDragFloat;

/// Toggles and counters for the renderer's debug primitives, read and written
/// through the app's render services rather than the render device.
class RuntimeDebugPrimitivesSection final : public UICompoundWidget
{
  public:
    explicit RuntimeDebugPrimitivesSection(std::string name = "RuntimeDebugPrimitives");
    void sync(const App* app);

  protected:
    void construct() override;

  private:
    std::shared_ptr<UIText>    _counts;
    std::shared_ptr<UICheckBox> _enabled;
    std::shared_ptr<UICheckBox> _depth;
    std::shared_ptr<UICheckBox> _lines;
    std::shared_ptr<UICheckBox> _shapes;
    std::shared_ptr<UICheckBox> _normals;
    std::shared_ptr<UICheckBox> _normalsStatic;
    std::shared_ptr<UICheckBox> _normalsSkinned;
    std::shared_ptr<UICheckBox> _normalsOnlySelected;
    std::shared_ptr<UICheckBox> _normalsColorByNormal;
    std::shared_ptr<UIDragFloat> _normalsMaxMeshes;
    std::shared_ptr<UIDragFloat> _normalsLengthScale;
};

} // namespace ya

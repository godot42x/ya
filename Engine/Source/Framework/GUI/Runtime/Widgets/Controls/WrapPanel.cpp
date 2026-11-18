#include "GUI/Widgets/Controls/WrapPanel.h"

namespace ya
{

UIWrapPanel::UIWrapPanel(std::string name, std::string styleKey)
    : UIElement(std::move(name), std::move(styleKey))
{
    bindHostLayout(_wrapLayout);
}

glm::vec2 UIWrapPanel::computeDesiredSize() const
{
    return _wrapLayout.measure(*this);
}

glm::vec2 UIWrapPanel::computeDesiredSizeForWidth(float availableWidth) const
{
    return _wrapLayout.measureForWidth(*this, availableWidth);
}

std::unique_ptr<UISlot> UIWrapPanel::createSlotForChild(UIElement& child)
{
    return _wrapLayout.createSlot(*this, child);
}

void UIWrapPanel::appendRuntimeLayoutDiagnostics(nlohmann::json& node) const
{
    node["type"]        = "wrap";
    node["spacing"]     = _wrapLayout.getSpacing();
    node["lineSpacing"] = _wrapLayout.getLineSpacing();
    node["padding"]     = {{"x", _wrapLayout.getPadding().x}, {"y", _wrapLayout.getPadding().y}};
    node["lineAlignment"] = static_cast<int>(_wrapLayout.getLineAlignment());
}

} // namespace ya

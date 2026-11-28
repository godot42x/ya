#pragma once

#include "GUI/Layout/UIWrapLayout.h"
#include "GUI/Widgets/UIElement.h"

namespace ya
{

/// Layout host for UIWrapLayout.
///
/// Exists as its own widget for the same reason UIContainer exists for the box: the layout
/// is bound to the element, so the tree tells you which algorithm arranges a subtree.
struct YA_GUI_API UIWrapPanel : public UIElement
{
    YA_REFLECT_BEGIN(UIWrapPanel, UIElement)
        YA_REFLECT_FIELD(_wrapLayout, .instanceEditable())
    YA_REFLECT_END()

    explicit UIWrapPanel(std::string name = "Wrap", std::string styleKey = {});

    [[nodiscard]] type_index_t getTypeIndex() const override { return ya::type_index_v<UIWrapPanel>; }

    [[nodiscard]] UIWrapLayout&       getWrapLayout() { return _wrapLayout; }
    [[nodiscard]] const UIWrapLayout& getWrapLayout() const { return _wrapLayout; }

    [[nodiscard]] glm::vec2 computeDesiredSize() const override;
    /// Wrapping makes the height a function of the width, so a host that knows the width
    /// gets the real height instead of one line.
    [[nodiscard]] glm::vec2 computeDesiredSizeForWidth(float availableWidth) const override;
    std::unique_ptr<UISlot> createSlotForChild(UIElement& child) override;
    void                    appendRuntimeLayoutDiagnostics(nlohmann::json& node) const override;

    void setSpacing(float value) { _wrapLayout.setSpacing(value); }
    void setLineSpacing(float value) { _wrapLayout.setLineSpacing(value); }
    void setPadding(glm::vec2 value) { _wrapLayout.setPadding(value); }
    void setLineAlignment(EWidgetAlignH value) { _wrapLayout.setLineAlignment(value); }
    /// 0 flows each child at its own size; N gives them equal shares of the width.
    void setColumns(uint32_t value) { _wrapLayout.setColumns(value); }
    void setMinColumnWidth(float value) { _wrapLayout.setMinColumnWidth(value); }

private:
    UIWrapLayout _wrapLayout;
};

} // namespace ya

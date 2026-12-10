#pragma once

#include "GUI/Layout/UICanvasLayout.h"
#include "GUI/Widgets/Theme.h"
#include "GUI/Widgets/UIElement.h"

#include <functional>

namespace ya
{

/// Full-screen popup overlay attached to the tree's Popup layer
/// (gui-app-bootstrap Phase 4).
///
/// One shared detach-safe mechanism behind popup-like surfaces.
///
/// Modal is input capture only (UE / Qt / Win32 modal window):
///   - Modal (`_bModal`) keeps mouse and keyboard on this overlay until
///     content actions / Esc. Outside clicks are consumed and do **not**
///     dismiss a modal. The overlay paints no chrome.
///   - Non-modal popups dismiss on outside click / Esc.
///   - Opening takes keyboard focus; Esc always dismisses.
///   - Dim / blur / hide-the-world is not a popup flag: stack a fill
///     Border, Image, or custom widget under the content (HitTestInvisible
///     if it should not steal hits). Fill canvas children keep their
///     authored slot; the popup-owned content slot is the first non-fill
///     child (`_contentPos` / `_contentExtent`, overridable in derived
///     classes). Children are hit-tested BEFORE the overlay.
///
/// Lifecycle: created via make_shared, opened with open() and closed with
/// close() / dismiss. The overlay detaches itself on close.
struct YA_GUI_API UIPopupOverlay : public UIElement, public UIStyledWidget<UIPopupOverlay, FPopupStyle>
{
    YA_REFLECT_BEGIN(UIPopupOverlay, UIElement)
    YA_REFLECT_FIELD(_bModal, .instanceEditable())
    YA_REFLECT_FIELD(_contentPos, .instanceEditable())
    YA_REFLECT_FIELD(_contentExtent, .instanceEditable())
    YA_REFLECT_END()

    YA_GUI_AUTHORED_STYLE_IO(FPopupStyle)

    explicit UIPopupOverlay(std::string name = "PopupOverlay", std::string styleKey = "popup")
        : UIElement(std::move(name), std::move(styleKey))
    {
        installLayout(std::make_unique<UICanvasLayout>());
        _hitFilter   = EWidgetHitFilter::Stop;
        _focusPolicy = EWidgetFocusPolicy::Focusable;
    }

    enum class EOverlayRole : uint8_t
    {
        Popup,
        Modal,
    };

    [[nodiscard]] type_index_t getTypeIndex() const override { return ya::type_index_v<UIPopupOverlay>; }

    [[nodiscard]] EOverlayRole getRole() const { return _bModal ? EOverlayRole::Modal : EOverlayRole::Popup; }
    void setRole(EOverlayRole role) { _bModal = role == EOverlayRole::Modal; }
    [[nodiscard]] bool isModal() const { return getRole() == EOverlayRole::Modal; }

    bool    _bModal          = false;
    /// Content child origin in tree-local logical pixels.
    glm::vec2 _contentPos = {0.0f, 0.0f};
    /// Optional content extent for the popup-owned canvas slot. When non-zero
    /// on an axis, the base popup sizes that axis from this value (preferred
    /// size under Auto) instead of the child's desired size. Menu still
    /// overrides with fixedSize; Dialog uses the same field via preferredSize.
    glm::vec2 _contentExtent = {0.0f, 0.0f};

    /// Fired when the overlay is dismissed by shield click / Esc / close().
    std::function<void()> _onDismiss;

    /// Attach to `tree`'s Popup layer and take keyboard focus. Also the
    /// per-open arming point for derived overlays: close() consumes `_onDismiss`
    /// (a dismissal fires once), so a reusable overlay installs its dismissal
    /// wiring here instead of in its factory. Virtual for that reason: a dialog
    /// opened through a UIPopupOverlay reference still arms itself.
    virtual void open(WidgetTree& tree);
    /// Detach + release focus + fire _onDismiss (safe to call when closed).
    void close();
    /// Same as close(); used by shield/Esc handling.
    void dismiss() { close(); }

    /// Place a popup panel inside the tree viewport. Prefer `preferredTopLeft`.
    /// If that would overflow vertically and `flipAroundAnchor` is set, open
    /// above the anchor when that fits; then clamp remaining overflow in.
    [[nodiscard]] static glm::vec2 fitContentPos(const WidgetTree& tree,
                                                 glm::vec2         preferredTopLeft,
                                                 glm::vec2         contentExtent,
                                                 const Rect2D*     flipAroundAnchor = nullptr);

    void appendRuntimeLayoutDiagnostics(nlohmann::json& node) const override { node["type"] = "canvas"; }
    void appendRuntimeDiagnostics(nlohmann::json& node, const WidgetTree&) const override {
        node["control"] = {{"type", "popupOverlay"}, {"modal", _bModal}};
    }
    /// A non-modal popup shield is invisible to the user: it swallows presses
    /// (dismiss) but is transparent to hover, so the menu bar item underneath
    /// keeps its hover-switch. A modal shield blocks hover and presses.
    [[nodiscard]] bool isHoverTransparent() const override { return !_bModal; }
    bool handleInputEvent(const Event& event, const WidgetEventContext& ctx) override;

  protected:
    void applyAssignedLayout(const Rect2D& rect) override;
    [[nodiscard]] bool assignedLayoutInputsUnchanged() const override;
    /// Content rect (first visible child) resolved by the last layout.
    [[nodiscard]] const Rect2D* contentLayoutRect() const;
    /// Resolve the popup-owned canvas slot args for the visible content child.
    /// The base popup anchors top-left at `_contentPos` and sizes from
    /// `_contentExtent` when set, otherwise the child's desired size.
    [[nodiscard]] virtual FCanvasSlotArgs resolveContentSlotArgs(const UIElement& child) const;

  private:
    /// Self-hold while open: the overlay is created via make_shared and the
    /// tree may be its only owner; close() detaches (releasing the tree's
    /// reference) before it finishes, so the overlay must keep itself alive
    /// until close() returns.
    std::shared_ptr<UIElement> _selfHold;
    glm::vec2                  _appliedContentPos{};
    glm::vec2                  _appliedContentExtent{};
};

} // namespace ya

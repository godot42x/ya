#pragma once

#include "GUI/Widgets/Controls/PopupOverlay.h"

#include <functional>
#include <memory>
#include <string>

namespace ya
{

/// Modal dialog: UIPopupOverlay with `_bModal` so mouse/keyboard stay on the
/// dialog until OK / Cancel / Esc. No framework dim; stack a fill widget
/// under the chrome if the app wants to hide or blur the world. Adds a
/// title bar, a content slot and OK/Cancel buttons; the result is reported
/// through `_onClosed(bConfirmed)`.
struct YA_GUI_API UIDialog : public UIPopupOverlay
{
    explicit UIDialog(std::string name = "Dialog") : UIPopupOverlay(std::move(name), "popup") {}

    [[nodiscard]] type_index_t getTypeIndex() const override { return ya::type_index_v<UIDialog>; }

    /// Build a modal dialog: `title` on top, `content` in the middle, OK /
    /// Cancel at the bottom. The dialog sizes itself around the content.
    static std::shared_ptr<UIDialog> create(std::string title, std::shared_ptr<UIElement> content);

    /// Fired once when the dialog closes: true = OK, false = Cancel / Esc.
    /// Outside clicks on a modal do not close it. Set before open(): every open
    /// reports through the handler that was current when it opened.
    std::function<void(bool bConfirmed)> _onClosed;

    /// Attach to the tree's Popup layer and arm the Esc / dismiss path for this
    /// open. A dialog instance can be closed and opened again: closing consumes
    /// the overlay's dismissal callback, so the per-open wiring is (re)installed
    /// here rather than in create().
    void open(WidgetTree& tree) override;

  protected:
    [[nodiscard]] FCanvasSlotArgs resolveContentSlotArgs(const UIElement& child) const override;
    /// Single close entry for OK / Cancel / Esc / host close: take the handler of
    /// this open, close the overlay, then report (once).
    void closeWithResult(bool bConfirmed);

  private:
    /// Take the handler of the current open and run it once. Both closeWithResult
    /// and the overlay's dismissal callback route through here.
    void reportClosed(bool bConfirmed);
};

} // namespace ya

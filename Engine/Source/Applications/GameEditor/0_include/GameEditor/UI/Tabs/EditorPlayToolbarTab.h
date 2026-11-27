#pragma once

#include "GUI/Widgets/CompoundWidget.h"

#include <memory>

namespace ya
{

class ActionMap;
struct App;
struct UIButton;

/// Thin Play / Stop / Simulate row. This is a Level owned dock tab so it can
/// sit above the Viewport; it is not chrome and not Runtime Tools. The
/// buttons are centered; the active mode's button is highlighted.
class EditorPlayToolbarTab : public UICompoundWidget
{
  public:
    /// `actions` is the root's command table handle: the transport buttons
    /// resolve it on click, so a tab hosted past its window session degrades to
    /// a no-op instead of executing through a dead map.
    EditorPlayToolbarTab(std::weak_ptr<ActionMap> actions = {}, App* app = nullptr);

    void onAttached() override;
    void tick(float deltaSeconds) override;
    void onSpawnComplete();

  protected:
    void construct() override;

  private:
    std::weak_ptr<ActionMap>  _actions;
    App*                     _app = nullptr;

    std::shared_ptr<UIButton> _playButton;
    std::shared_ptr<UIButton> _simulateButton;
    std::shared_ptr<UIButton> _stopButton;
    std::shared_ptr<UIButton> _detachButton;

    void refresh();
};

} // namespace ya

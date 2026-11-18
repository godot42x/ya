#include "GUI/Widgets/Controls/Panel.h"

namespace ya
{

// The key function for UICanvasPanel: emitting the vtable and typeinfo exactly
// once (here, in ya-gui-widgets) is what makes dynamic_cast<UICanvasPanel*> work
// from another module. With no out-of-line member the class has no key function,
// so every using translation unit emits a weak copy of both, the linker keeps
// one per image, and RTTI comparisons across the module boundary fail -- while
// typeid still prints the correct name, which makes the failure look like a
// wrong-widget bug rather than a linkage one.
//
// The editor host-dock windowed test caught exactly that:
// EditorNativeTearOffTest.HostEditorDockOnTreeDrawsTitleTabBar found a child
// named EditorTornTitleBar whose typeid was ya::UICanvasPanel, yet
// dynamic_cast<UICanvasPanel*> returned null.
UICanvasPanel::~UICanvasPanel() = default;

} // namespace ya

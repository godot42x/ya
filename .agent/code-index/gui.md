# GUI 与 2D 合成入口

[返回总入口](README.md)。这里只列已核对的 GUI 合成与 Render2D 入口，规则与用法仍以源码为准。

| 功能与职责 | 源码入口 | 回归验证 |
| --- | --- | --- |
| 一帧 UI 快照的共享录制：清屏、compose pass、宿主扩展内容与提交前回调（窗口与离屏共用） | [GUISnapshotRecord.h](../../Engine/Source/Framework/GUI/Runtime/Compose/0_include/GUI/Compose/GUISnapshotRecord.h) | [UIRender main](../../Engine/Programs/UIRender/Source/main.cpp)、GUIWorkbench Document 页 |
| GUI host 进程核心与可执行文件目录：不初始化文件系统，VFS 挂载由 game runtime 组合 | [AppBootstrap.h](../../Engine/Source/Framework/GUI/Host/0_include/GUI/Host/AppBootstrap.h) | [AppBootstrap.cpp](../../Engine/Source/Framework/GUI/Host/Bootstrap/AppBootstrap.cpp) |
| 一个渲染目标的 2D 管线与录制器会话：PSO 缓存、上传环与描述符生命周期 | [ScreenDraw.h](../../Engine/Source/Framework/Render/Render2D/0_include/Render2D/ScreenDraw.h) | `./ya test --target ya` |
| 2D 分批的索引寻址策略：设备没有 base-vertex draw 时在写侧把批起点折进索引，draw 的 base 为 0 | [TextureTableBatch.h](../../Engine/Source/Framework/Render/Render2D/0_include/Render2D/TextureTableBatch.h) | [ScreenBatchIndexBaseTest.cpp](../../Engine/Test/Source/Render2D/ScreenBatchIndexBaseTest.cpp) |
| 把 ScreenDrawPipelines / ScreenDrawRecorder 的初始化与销毁收进一个设备级对象 | [ScreenDrawSession.h](../../Engine/Source/Framework/Render/Render2D/0_include/Render2D/ScreenDrawSession.h) | [UIRender main](../../Engine/Programs/UIRender/Source/main.cpp) |
| 离屏/交换链 surface 的 prepare 与 record：布局由 surface 自己持有 | [GUIRenderSurface.h](../../Engine/Source/Framework/GUI/Runtime/Compose/0_include/GUI/Compose/GUIRenderSurface.h) | GUIWorkbench offscreen-shot |
| 可绑定本地化文本：key + args 解析为 Reactive，语言切换就地刷新 | [LocalizedText.h](../../Engine/Source/Framework/GUI/Runtime/Binding/0_include/GUI/Binding/LocalizedText.h) | [LocalizedTextTest.cpp](../../Engine/Test/Source/GuiWidgets/LocalizedTextTest.cpp) |
| 编辑器 chrome 本地化表加载与 `editorTr`/`editorText` 入口 | [EditorLocalization.h](../../Engine/Source/Applications/GameEditor/0_include/GameEditor/Localization/EditorLocalization.h) | — |
| 编辑器 chrome 主题值与生成片段：类型/密度 token 的 C++ 投影 | [EditorTheme.h](../../Engine/Source/Framework/GUI/Tooling/0_include/GUI/Tooling/EditorTheme.h)、[EditorThemeTokens.inc](../../Engine/Source/Framework/GUI/Tooling/0_include/GUI/Tooling/EditorThemeTokens.inc) | `Design/gen_editor_theme.py --check`、`Design/check_token_wiring.py` |
| 事件派发的嵌套诊断与注入入口：`WidgetTree` 用 `_dispatchDepth` 判定最外层派发，嵌套派发经 RAII `FDispatchScope` 保存/恢复 `_lastRouteTrace` 与 pointer/focus path，只有最外层的结果外泄；`injectClick(UIElement&)` 是自动化的注入入口（`ui.click` 委托它），派发中调用抛具名拒绝，`isDispatchingEvent()` 暴露判定 | [WidgetTree.h](../../Engine/Source/Framework/GUI/Runtime/Widgets/0_include/GUI/Widgets/WidgetTree.h) | [WidgetTreeDispatchNestingTest.cpp](../../Engine/Test/Source/GuiFramework/WidgetTreeDispatchNestingTest.cpp) |
| 派发期延迟销毁：`WidgetTree::destroy` / `detach` 立即摘边并清成员状态，被释放的子边由 per-tree 队列持有，最外层 dispatch 返回后按 FIFO 释放；`removeChildEdge` 在派发中把 dropped 引用交给安全点，派发外仍立即释放 | [WidgetTree.h](../../Engine/Source/Framework/GUI/Runtime/Widgets/0_include/GUI/Widgets/WidgetTree.h) | [WidgetTreeDeferredDestroyTest.cpp](../../Engine/Test/Source/GuiFramework/WidgetTreeDeferredDestroyTest.cpp) |
| `ui.find` 引擎侧：按名称/可见文本查找控件，返回布局矩形、可见性与可交互状态 | [UiWidgetSearch.h](../../Engine/Source/Framework/GUI/Runtime/Widgets/0_include/GUI/Widgets/UiWidgetSearch.h) | [UiWidgetSearchTest.cpp](../../Engine/Test/Source/GuiWidgets/UiWidgetSearchTest.cpp) |

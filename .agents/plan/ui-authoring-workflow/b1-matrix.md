# B1 编辑器 UI 依赖矩阵（main vs agent/uaw2）

结论：原 B1 假设的 WidgetTree/UILayout 基座**大部分已经在 main**（main 是 `attachToLayer` +
typed attach 的超集）；真正缺失的是 localization / theme / controls / editor ops 四类依赖。
B1 因此从 localization 基础开始，WidgetTree 可选能力按实际消费者再补。

| 依赖 | main 状态 | uaw2 状态 | 处理 |
| --- | --- | --- | --- |
| `WidgetTree::attachToLayer` / typed attach / detached child | 已有（超集） | 仅 attachToLayer | 不搬 |
| `WidgetTree` inputScope / isInsideInputScope | 无 | 有，但 GameEditor/设计词汇无消费者 | 等模态输入需求再补 |
| `WidgetTree` deferDestroy / isDispatching | 无 | 有，消费者是 runtime ScriptApi | 归 runtime 脚本 track，不阻塞 editor UI |
| `WidgetTree` childConnected/Disconnected/Moved | main 用 attach/detach 内联等价 | 有集中序列 | 不搬 |
| `UILayout` UIWrapLayout / WrapPanel / measureForWidth | 无 | 有；仅 EditorDebugImagesTab 使用 | 随该 tab 的屏幕批次再补 |
| `UIBoxLayout` 默认 direction/spacing | Horizontal / 4 | Vertical / 0 | 属视觉基线差异，逐屏验收时再定 |
| `Core::LocalizationManager` + `GUI::LocalizedText` | **无** | 有（208+122+87+80 行） | **B1a 第一优先（编辑器大量文本依赖）** |
| `GameEditor::EditorLocalization` | **无** | 有（42+73 行 + `Engine/Content/Locale/editor.zh.json`） | B1a 一并落地 |
| `GUI::EditorThemeTokens.inc` / `gen_editor_theme.py` | 无；main 为手写 `EditorTheme.h` | 有生成链 | B2 与 main 新键对账后再搬 |
| 缺失控件文件 | `Panel.cpp`、`WrapPanel`、`DockHideTabBarAffordance.cpp`、`UiWidgetSearch`、`TextOverflow.h`、`UIGeometry.h` | 有 | B2 按屏幕依赖补 |
| 缺失 editor ops | `EditorComponentUndo`、`EditorUiFindApi` | 有 | B3 随 Inspector/Find 屏补 |
| 非 UI：打包/渲染/wasm/gl/阴影 | main 为较新架构 | 历史实现有旧架构支持（见本地恢复台账） | 独立 convergence track |

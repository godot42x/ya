# 全编辑器设计范围

## 原则

- **设计先行**：先在 `Script/ui-design` / `Design` 出整块编辑器设计板（同一套 tokens、同一个 shell），
  设计冻结后再做 C++ 重构；不按单个面板先写实现，避免面板级设计被整体推翻。
- 设计板只决定视觉与信息架构；组件表是唯一词汇，渲染器表达不了时扩展词汇或构建失败，不允许近似。
- 静态 HTML/SVG 产物不入运行时，也不成为第二份布局数据。

## 设计层级（从上到下）

| 层 | 内容 |
| --- | --- |
| 1. Shell | 窗口 chrome、标题/菜单带、文档 tab strip、状态栏、toast |
| 2. Dock | 分割条、dock tab、浮动窗口、拖拽/吸附目标、tab 溢出、空 dock、最小尺寸 |
| 3. Shared chrome | panel frame/header、section/group、property row（label/value/field）、list/tree row、toolbar/segmented、tab、scrollbar、search/filter、breadcrumb、empty/loading/error、splitter、context menu |
| 4. Panels | Hierarchy、Content Browser、Inspector、Asset Inspector、Viewport、Play Toolbar、Render Settings、Runtime Tools、Debug Images、Stats、Tile Palette、Animation Set、Font Atlas、UIDesigner、Document Editor、Level Editor |
| 5. Dialogs | Settings、Confirm、File Picker、Name Prompt |
| 6. States | default/hover/pressed/selected/focused/disabled/drag/drop；empty/loading/error；窄面板；2x DPI；主题变体 |

## 可以先行、不依赖单面板定稿的部分

1. 设计令牌：surface / ink / spacing / radius / hairline / type，与现有 `EditorTheme.h` 逐项对账。
2. 设计系统词汇：Shell、DockRegion、TabStrip、PanelFrame、SectionHeader、PropertyRow、ListRow、Toolbar、MenuBar、StatusBar、Dialog、ScrollViewport。
3. 编辑器信息架构：默认 dock 布局、每个 panel 的最小宽高、哪些 tab 属于同一 dock、浮动/tear-off 场景。
4. 共享控件基础：已落 `DockHideTabBarAffordance` / `UICanvasPanel` key function、`UiWidgetSearch`；
   `WrapPanel` / `TextOverflow` / `UIGeometry` 按设计实际使用再补。

## 重构波次（设计冻结后）

1. Shell + Dock：先把所有 panel 的宿主、tab 与分割行为定下来。
2. Shared chrome / controls：panel frame、section、property row、list row、toolbar。
3. Browser 类：Hierarchy、Content Browser、Asset Inspector。
4. Property 类：Inspector、Render Settings、Runtime Tools。
5. Viewport / Play Toolbar / Debug Images / Stats。
6. Tile Palette / Animation Set / Font Atlas / UIDesigner / Document Editor / Level Editor。
7. Settings / Dialogs 与全局状态。

Inspector 属于第 4 波；不应作为第一块单独实现。

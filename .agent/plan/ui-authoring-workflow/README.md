# UI 工作流（设计稿 → `.yaui` → 离线出图）

来自 UI 工作流探索线的计划档案，作为编辑器整体重构的前置：记录"一套词汇、多个消费者、
每层一个真源"的方向与探索过程。

## 本次移植范围（2026-11-18）

已落地：`Script/ui-design`（TSX 设计稿 → 静态 HTML）、`adapters/ya-yaui`
（IR → `.yaui`）、`Script/ya_{ir_parity,paint_to_html,ui_compare}.py`、
`Example/2DRpgPrototype/Design/`（tokens / board / SVG）、`Engine/Programs/UIRender`
（`.yaui` → 布局树 JSON / 离屏 GPU 截图）、`Example/GUIWorkbench` 的 Document 页与
`--document` / `--dump-tree`、以及无窗口 Vulkan 设备。

**未移植**：主题 token 生成（`EditorThemeTokens.inc`、`Design/gen_editor_theme.py`、
20 处 GameEditor include 改名）。当前分支的 `GameEditor/UI/Shell/EditorTheme.h` 是更新且手写的
版本，直接搬会覆盖它的新键（如 `kDebugPreviewHeight`、`kFieldPadding`）；token 单一真源应作为
后续编辑体重构的一部分重做，而不是回退现有主题。

文档中出现的 `Script/ui/`、`components.json` 是方向稿的设想；实际落点是 `Script/ui-design`，
组件表尚未冻结。

当前基线、批次与验收见 [current.md](current.md)。

# 功能找回清单（编辑器 / UI）

## 原则

- 以**能力**为单位找回，不以来源分支或来源提交为单位；计划只写「能力 / 当前状态 / 验收」。
- 唯一顺序源与逐提交处理状态放在本地有序台账（`.agent/tracking/feature-recovery-ordered.tsv`，不入库），计划页不重复流水。
- 每批一个 **0–20 个提交的窗口**：整窗 fuzz/对抗 review → 整理成可独立验收的小提交 → 看情况合并；不造 giant commit，允许去掉无用中间态与反复 revert。
- 差异过大不 cherry-pick，按当前目录/类型重写；能复用现有扩展点就复用。
- 每批必须带能力测试 + 真实启动/场景验收后再合；生成物与临时脚手架不入库。

## 已找回（main）

- 设计工具链：静态设计页、语义 IR 双渲染、`.yaui` 适配、布局 manifest、HTML 投影、绘制投影、设计/引擎并排、IR 对齐校验、无窗口 Vulkan 出图、UI 快照录制归 Compose、GUIWorkbench 挂 `.yaui` 文档。
- 编辑器主题：EditorTheme 移入 GUI Tooling，token 由 `Design/gen_editor_theme.py` 生成（13 个常量均有读者）。
- 编辑器 UI 依赖审计与 localization 基础：Core LocalizationManager + GUI LocalizedText + EditorLocalization（静态 chrome）。
- `.yaui` 槽位容错解析（canvas/box/content）+ 原示例恢复。
- RTTI key function + UiWidgetSearch（`editor.ui.find` 的引擎侧）。
- R1 组件增删 undo：移除不再不可逆。
- R2 `editor.ui.find` + editor window tree resolver。
- R3 wrap 布局与文本 overflow：`UIWrapLayout`/`WrapPanel`、按宽度测量与沿容器链下传、box 按 arrange 宽度定子项、布局多趟收敛；文本 overflow 默认 Clip、可 opt-in Ellipsis；expander 几何由 style 声明。

## 待找回（窗口顺序）

编辑器 / UI：
- localization 后续：live chrome refresh、语言切换面板、chrome 文本反应式绑定（去掉每帧 relocalize）、locale lint。
- Editor Debug：通道开关、debug image 按图像缓存、卡片布局。
- Render 设置接入运行设置面板。
- audio preview、content browser tile identity、ActionMap、automation。

非 UI track（独立推进）：Tray / Package / Render3D / Shadow / GL / Wasm / Resource / Prefab / Core / Network / Script。

## 验收

每批：相关单测 + GUIWorkbench 场景 + `./ya run-editor HelloMaterial -- --exit-after-frame=1/30` 退出 0（GPU 改动）；完整批次跑 `./ya test --target ya`。

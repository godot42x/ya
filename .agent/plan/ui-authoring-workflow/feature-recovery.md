# 功能找回清单（编辑器 / UI）

## 原则

- 以**特征线（一条 worktree 的能力）**为单位找回，不以提交时间顺序或主题表组织；计划只写「能力 / 当前状态 / 验收」。
- 语义基准是既有实现（领先约 800 个提交）：按顺序把它的提交 apply 回来，冲突按目标语义解决；我方只保留材质/资源重构带来的必要差异，每个提交顺带 review 其实现是否合理。
- 唯一顺序源是本地特征线清单（`.agent/tracking/feature-lines.tsv`，按 worktree 能力归并、同线提交连续排列）与逐提交状态台账（`.agent/tracking/feature-recovery-ordered.tsv`），均不入库；计划页不重复流水。
- 既有实现是多 worktree 并行、随后逐提交并回主线，主线顺序会把多条特征线交错误排；恢复前先按特征线把提交归并成连续序列，再按特征线首次出现顺序推进。
- 恢复单位是**特征线**：线内提交按原顺序连续处理，线内可再切 0–20 个提交的小批；一条线做完再做下一条。
- 不做逐提交硬贴：按线把连续提交在各自原 base 上重放成临时分支，再整体回贴到当前 main（`include/`→`0_include/`），冲突按目标语义解决；不造 giant commit，允许去掉无用中间态与反复 revert。
- 每批必须带能力测试 + 真实启动/场景验收后再合；生成物与临时脚手架不入库。

## 已找回（main）

- 设计工具链：静态设计页、语义 IR 双渲染、`.yaui` 适配、布局 manifest、HTML 投影、绘制投影、设计/引擎并排、IR 对齐校验、无窗口 Vulkan 出图、UI 快照录制归 Compose、GUIWorkbench 挂 `.yaui` 文档。
- 编辑器主题：EditorTheme 移入 GUI Tooling，token 由 `Design/gen_editor_theme.py` 生成（13 个常量均有读者）。
- 编辑器 UI 依赖审计与 localization 基础：Core LocalizationManager + GUI LocalizedText + EditorLocalization（静态 chrome）。
- 游戏脚本世界拾取与合成指针：world.screenToWorld / world.worldToScreen、input:getMousePosition，坐标映射与真实输入同源。
- 游戏脚本菜单面：Menu 的 clearItems / addItem / openAtPixel / close 与 onChosen。
- 编辑器 chrome 本地化：菜单栏/页签标题响应式绑定、设置面板语言切换与持久化、chrome locale lint 纳入 `./ya lint`（editor-locale）。
- 渲染/deferred 资源与 Pass：Orchestrator 内联进 Pipeline、DeferredResourceContext 资源层、descriptor 类型池、DeferredPassInterface、GBuffer renderArea 取 View extent。
- 渲染/app 边界：surface 显示声明进入 plan、AppRenderServices 窄接口、窗口集合由应用声明并 acquire、模块只提供内容。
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

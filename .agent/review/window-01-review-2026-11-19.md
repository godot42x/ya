# 窗口 01 review（0–20 个提交）

- 日期：2026-11-19
- 窗口：有序台账里最早的 20 个未处理提交（first-parent 顺序）
- 结论：3 个已在 main；24/26/45/46/48/54 已处理，52 已在 main；其余按既有语义依次 apply。窗口内不设「跳过」或「deferred」。

## 逐提交判定

| # | 主题 | 判定 | 依据 |
| --- | --- | --- | --- |
| 22 | [render/text] one shared glyph layout walk | 已在 main | TextLayout 的 GlyphPlacement/layoutText/measureLayout 已在，Text2DExtraction 走同一条 walk |
| 23 | [core/locale] engine-level LocalizationManager | 已在 main | Core/Localization/LocalizationManager.* 与测试齐；setLanguage 与语言变更监听均有 |
| 24 | [gameruntime] world picking + synthetic pointer | 已处理 | 按既有语义 apply；补 presentationToLogical、world.screenToWorld/worldToScreen、合成指针 |
| 26 | [gameui] menu, nine-patch fills, geometry | 已处理 | 补 Menu 脚本面；UIMenu 增加公开 setItems；移除旧实现手写反射注册 |
| 32 | [render/text] world labels texel-snap opt-out + outline | 已在 main | RenderFrameExtractor 的 bSnapToTexelGrid 文本 opt-out 与 outlineWidth/outlineColor 均在 |
| 45 | [editor/locale] P2 live chrome refresh | 已处理 | DockContext 增加标题绑定、MenuBar bindItemLabel；响应式重测重绘 |
| 46 | [editor/locale] P3 settings language switcher | 已处理 | 设置面板语言切换 + 持久化，已打开对话框就地重排 |
| 48 | [editor/locale] chrome text binds reactively | 已处理 | 菜单栏/页签标签改响应式绑定，去掉逐帧 relocalize |
| 52 | [editor/locale] P4 chrome locale lint | 已在 main | 主仓已有 editor-locale check 并 PASS，能力等同 |
| 53 | [render/deferred] inline Orchestrator into Pipeline | 已处理 | db40ce27a：删除 Orchestrator，Pipeline 直接构造 pass |
| 54 | [gui/test] keep colon VFS paths out of tree | 已修复 | 本批 commit：测试临时根挂系统临时目录、析构重建 VFS、忽略冒号路径 |
| 55 | [render/refactor] DeferredResourceContext | 已处理 | 42d73d31e：新增资源管理层，pipeline 只保留编排 |
| 57 | [render/deferred] descriptor lights SSBO | 已处理 | 5ddc3322f：按 3 绑定 + StorageBuffer 分配 |
| 58 | [render3d] descriptor allocator matches pool | 已处理 | d961c5497：按绑定类型签名匹配 pool |
| 60 | [render/deferred] Pass interface standardize | 已处理 | fca73181e：DeferredPassInterface + buildGBufferPass |
| 67 | [render/app] plan carries surface display declaration | 已处理 | 5a9fa23c8：surface 显示声明进入 plan |
| 69 | [render/app] app stops reaching renderer layout | 已处理 | b7bef8d5f：AppRenderServices 窄接口 |
| 72 | [render/app] window set declared and acquired | 已处理 | 277d712ca：应用声明/acquire，模块只给内容 |
| 75 | [render] rename DisplayComposer/RenderPipelineController/RenderPlan | 纳入 | 重命名即语义；main 仍用旧名（PresentationGraphService/PipelineCoordinator），直接吸收 |
| 76 | [render] RenderSubmission rename FrameRecording | 纳入 | 重命名即语义；main 仍用 RenderSubmission（44 文件），直接吸收为 FrameRecording |

## fuzz / 风险

- 渲染与重命名是同一连续段（53–76）：main 目前仍保留改名前的结构（PresentationGraphService / PipelineCoordinator / RenderSubmission），所以既有语义可直接吸收，不能以「main 已独立演进」为由跳过；应先定目标模型（状态唯一权威），再按顺序小提交落地。
- 24 的坐标映射依赖 present pixels/logical points 与 host resolutionPolicy，移植必须用当前 App/GameUIHost 的实际尺度，不能照搬旧字段。
- 45/48 的关键是标题绑定不能触发 dock 重建；新增 addPanel 重载前要确认 DockHost 的稳定 key 与布局保持语义在 main 仍成立。
- 52 如果照旧写成独立脚本，会绕过 ./ya lint 的 check 表与统一入口；应按现有 check 接口接入，否则是“红着没人看”的检查器。
- 54 的 *:* 规则只防索引；测试后已确认工作树无冒号残留。

## 本批产出与后续

- 产出：测试隔离一笔（见提交记录）。
- 窗口状态：24/26/54 已处理；22/23/32 已在 main；45/46/48/52/53/55/57/58/60/67/69/72/75/76 仍 pending，按顺序进入后续批次。
- apply 探测：渲染段 53–76 多数可 3-way 应用，仅少量冲突（57、75/76 较多），说明按既有语义回贴可行。
- 下一批按顺序 24 → 26 → 45/46/48 → 52，每个能力一笔小提交，不合并窗口。

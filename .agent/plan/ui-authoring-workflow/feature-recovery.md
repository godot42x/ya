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

- 设计工具链：静态设计页、语义 IR 双渲染、.yaui 适配、布局 manifest、HTML 投影、绘制投影、设计/引擎并排、IR 对齐校验、无窗口 Vulkan 出图、UI 快照录制归 Compose、GUIWorkbench 挂 .yaui 文档。
- 编辑器主题：EditorTheme 移入 GUI Tooling，token 由 Design/gen_editor_theme.py 生成（13 个常量均有读者）。
- 编辑器 UI 依赖审计与 localization 基础：Core LocalizationManager + GUI LocalizedText + EditorLocalization（静态 chrome）。
- 游戏脚本世界拾取与合成指针：world.screenToWorld / world.worldToScreen、input:getMousePosition，坐标映射与真实输入同源。
- 游戏脚本菜单面：Menu 的 clearItems / addItem / openAtPixel / close 与 onChosen。
- 编辑器 chrome 本地化：菜单栏/页签标题响应式绑定、设置面板语言切换与持久化；chrome locale lint 纳入 ./ya lint。
- 渲染/deferred 资源与 Pass：Orchestrator 内联进 Pipeline、DeferredResourceContext、descriptor 类型池、DeferredPassInterface、GBuffer renderArea 取 View extent。
- 渲染/app 边界与命名：surface 显示声明进入 plan、AppRenderServices 窄接口、窗口集合由应用声明并 acquire；AppRenderSubsystem 唯一生命周期 owner、AppRenderCoordinator、RenderRuntime / ViewRenderData / SceneRenderData / PreparedView 收口；RenderDeviceState 直接改到最终名，不保留中间态。
- 渲染 R3 SSR：AfterLighting 固定点（Deferred/Forward）、独立 reflection 图、命中二分与渐进步进、surface 附件契约与 minStartOffset/allowOffscreenRays、无 normal 时从 depth 重建反射轴、垂直翻转归 effect context；真实运行截图与 pass 探针确认执行。另修 frame upload arena 的 uniform/storage usage 冲突。已知 Phong 材质的 GBuffer alpha 是 shininess，按 roughness 读取时 gloss 近 0，只有 PBR 表面可见；与既有语义一致，暂不改契约。
- 渲染线其余子线（R4 阴影/光照、R5 Forward/视图包、R6 AA/雾/透明/forwardlit、R7 清理/工具/能力门）尚未开始。

## 待找回（按特征线）

渲染机制（R1/R2/R3/R4/R5/R6 已收口；剩 43 笔。R3 的 8 笔 SSR 外，另吸收编辑器 SSR 设置面板与 Forward seam 两个前置，作为本线依赖先行落地。每批只在起点打一个 recover/<nn>-...-start tag）：

1. **R4 阴影与光照（已完成）**：133 graph exports、134 directional shadow fallback 0→1、148 shadow pass 录制（剔除了原调试日志）。132/337/576 剔除：132 是 Example 下的 ShadowTest 场景且依赖未找回资产；337/576 是 GL 能力回退（存储 buffer vs 固定数组、无 compute 的 point shadow cull），当前 Vulkan 后端不构建 GL，现状已是 SSBO。386 farPlane 依赖阴影余量线的 PointShadowSelection 前置，留到阴影余量没收。验收：开阴影真实启动 45 帧 exit 0、全量 1986 PASSED。未决观察：120 帧截图运行有 10 条验证消息（semaphore + descriptor update-while-pending），与阴影开关数量相同。
2. **R5 Forward 与视图包（已完成）**：191 camera packet、192 bucket packet、193 夹具折入 191、185+188 合成 forward 世界法线第二颜色目标、246 环境光 per-flight descriptor。255/257/259/260/261/262 的 debug-export 链与当前树冲突，整体转 R7 调试导出清理。验收：全量 1986 PASSED、编辑器 Forward 25 帧 exit 0（SSR 开，无 device lost）。
3a. **R6a AA/SSAO/overlay（已完成）**：401 FXAA、405 SSAO 4x4 blur、419 blur 设置与编辑器、413 debug 队列。验收：全量 1993 PASSED；编辑器 exit 0；FXAA/SSAO blur 开关两态截图 exit 0。
3b. **R6b 时序 AA/透明/forwardlit（已完成）**：距离雾 + 高度雾、TAA（Deferred 与 Forward 共用同一 resolve）、FXAA/TAA 合并成单一 AA 模式。验收：全量 2029 PASSED；编辑器 exit 0；Automation 切 Forward 后 25 帧 exit 0；Off/FXAA/TAA 三模式截图互异且 Off 保持基线。
    - 透明链（406/407/408/423）依赖材质表面态（MaterialSurfaceState/组件模板/MaterialData/MatParam），当前树没有，整体转材质/资源线；forwardlit 抽取（411/421）的 patch 里混着 surface/transparent 实现，也随之一并延后，待材质线补回后重做。
    - 417 debug normals 独立，可插批；462/521 属工具链/能力 tier，随 R7；559 的证据脚本依赖“Forward 灰化 TAA”旧终态，已被双策略 TAA 取代，跳过。
    - 踩坑：旧历史里 411 排在 408 之后，抽取/重命名类提交先确认上下文已具备；unity 分组变化会暴露隐式 include（本次 SSAOStage 缺 ViewGraphName），新 pass 落地时优先显式 include。
4. **R7 清理/工具/能力门（28 + debug-export 链）**：shader tooling 迁移、矩阵乘修正（mul 而非 Hadamard）、覆盖声明与子资源粒度、能力 tier、debug 日志门控、material pool 决策、GL 对齐；原 R5 剩余的 255/257/259/260/261/262 debug-export 链也在这里按新上下文重写。按依赖拆小批，纯清理可合并；每批保留可回滚起点。

每批节奏：review 原提交语义 → 路径过滤（.agent、Example、submodule gitlink 不入库）→ 3-way/重写 → 逐笔构建 + 全量测试 + GPU 真实启动；剔除与改写入本地台账。

渲染线之后（按依赖优先，不机械按首次出现；特征线内部仍连续）：

1. 资源/资产（81）：材质、纹理、资产管线，是渲染后的地基，也是 R6 透明/forwardlit 的前置。
    - **M1 表面语义（优先，重写而非 apply）**：alphaMode / alphaCutoff / opacity / doubleSided / blendMode 进现有材质参数与材质文档，GBuffer/forward 按材质选 cull、mask、blend，import 映射。旧提交建立在已移除的组件模板上，语义照搬、代码按 params/文档模型写。现状盘点：PBR 的 alphaMode/alphaCutoff 已在 UBO 且 GBuffer/Forward 已有 MASK discard；doubleSided 只在 authoring 结构里、无消费者；opacity 缺失（glTF 的 baseColorFactor.a 被丢）；Phong/Unlit 完全没有表面字段；GBuffer/Forward 各只有一条 cull=Back 管线。
      - M1a 作者/导入层：EAlphaMode 收进 Common/MaterialSurface.slang 单源，三个 family 统一 alphaMode/alphaCutoff/opacity（UBO）+ doubleSided（authoring）；runtime Material 增加 render-ready 双面副本；glTF 补 opacity 与零值兜底；反射/文档/导入测试。
      - M1b 渲染消费：GBuffer/Forward 按材质 doubleSided 选 cull 变体，Phong/Unlit 补 MASK discard 与背面法线翻转，BLEND 先排除出 GBuffer（透明链未回）。
      - M1c 透明入口：随 407/408/423 重写一起接 BLEND 与透明排序，不在 M1b 硬做。
    - **M2 材质作者链审计**：676/771/781/791/794/797/798/801/802/804/810 逐条对照现有 Material / MaterialDocument / MaterialDescPool，分成“已被重构覆盖”“能力仍缺、需移植”“旧组件模型不适用”；不整链 apply。
    - **R 资源修复**：355 已收（前向 Phong 平方反比）。441/450/460/461/526/531/564/565 等独立小批，每条单独验证。
    - **资产管线后段**：780-838（asset index、package/web、cook）依赖较多，放最后。
2. RHI/后端（约 123 pending）：描述符、present、后端契约；跨后端改动逐条验证。
3. GUI 基底（52）/托盘（62）/编辑器（17）：用户可见线，可并行 worktree，共享类型先定契约。
4. 阴影线余量（38）：接 R4 上下文收口。
5. 脚本（26）/核心运行时（25）。
6. 工具链/元数据（约 89 pending）、本地化（4）、其他（17）：多为流程/生成物/门禁，随对应能力落地。

UI/编辑器线（localization live refresh、Editor Debug、Render 设置接入、audio preview、content browser、ActionMap、automation）在 GUI/编辑器批次内排，不占渲染窗口。

## 验收

每批：相关单测 + GUIWorkbench 场景 + `./ya run-editor HelloMaterial -- --exit-after-frame=1/30` 退出 0（GPU 改动）；完整批次跑 `./ya test --target ya`。

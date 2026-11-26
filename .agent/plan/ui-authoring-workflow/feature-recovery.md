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
4. **R7 清理/工具/能力门（28 + debug-export 链；462 已落 c0b16dde3，521 在现树前提不成立——没有 SamplerCubeArray，也没有 GL 构建，gles3 档不可验收）**：shader tooling 迁移、矩阵乘修正（mul 而非 Hadamard）、覆盖声明与子资源粒度、能力 tier、debug 日志门控、material pool 决策、GL 对齐；原 R5 剩余的 255/257/259/260/261/262 debug-export 链也在这里按新上下文重写。按依赖拆小批，纯清理可合并；每批保留可回滚起点。
    - 进展：debug-export 链已按新上下文重写并落地两批（14：debug targets 变成按需拉取；15：导出跟着这一帧的请求、catalog 作为一个缓存条目）。剩余候选先各自确认当前树是否已有实现，再决定是否成批。
    - 批次 15 review 已收口（1 blocker：缓存越过 backend 生命周期，A/B 崩溃栈证实并修复；digest/注释/死代码若干），分支已 fast-forward 到 main；下一批进材质 M1a。

每批节奏：review 原提交语义 → 路径过滤（.agent、Example、submodule gitlink 不入库）→ 3-way/重写 → 逐笔构建 + 全量测试 + GPU 真实启动；剔除与改写入本地台账。

渲染线之后（按依赖优先，不机械按首次出现；特征线内部仍连续）：

1. 资源/资产（81）：材质、纹理、资产管线，是渲染后的地基，也是 R6 透明/forwardlit 的前置。
    - **M1 表面语义（优先，重写而非 apply）**：alphaMode / alphaCutoff / opacity / doubleSided / blendMode 进现有材质参数与材质文档，GBuffer/forward 按材质选 cull、mask、blend，import 映射。旧提交建立在已移除的组件模板上，语义照搬、代码按 params/文档模型写。现状盘点：PBR 的 alphaMode/alphaCutoff 已在 UBO 且 GBuffer/Forward 已有 MASK discard；doubleSided 只在 authoring 结构里、无消费者；opacity 缺失（glTF 的 baseColorFactor.a 被丢）；Phong/Unlit 完全没有表面字段；GBuffer/Forward 各只有一条 cull=Back 管线。
      - M1a 作者/导入层（已完成：表面语义由 a92a02aba / 55af5bbea / 080cf647a 落地，79fa00f77 把 EAlphaMode 收成 Common/MaterialSurface.slang 单源）。
      - M1b 渲染消费：GBuffer/Forward 按材质 doubleSided 选 cull 变体，Phong/Unlit 补 MASK discard 与背面法线翻转（现状：cull 变体与 MASK discard 已在 080cf647a；背面法线翻转仍缺，双面材质出现时才可见）。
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

## 剩余 568 项的结构（2026-11-21 梳理）

账：844 条 = example 72 + skip 126 + done 53 + processed 15 + covered 8 + dropped 2，
**pending 568**。`feature-lines.tsv` 的 status 只到 11-19，批次 1–17 之后渲染线已有
十几条实际落地（255/257/259–262/462/694/696 等），对账时按能力核验、不看 hash。

### 三档分类

1. **当前构建验收不了**（约 150 项，不做）：RHI/后端 123 里 62 条 GL/GLES、23 条
   wasm/WebGL；托盘应用 62 条（独立产品线，需要 AppKit 托盘宿主）；工具链 89 里的
   窗口化/CI/打包类。判据同 521/633：没有对应构建目标，改完也没有东西能证明它对。
2. **有前置链，不能单独 pick**（约 250 项）：
   - 阴影 38：缺“视图包选灯”这一层（现在按列表顺序 + 设置预算），所以
     263/285/289/293/271/265 没有落点；缺三图拆分与 cube-array 绑定（现在单 46 层
     atlas + 每灯 SamplerCube），所以 299/307/311/843 也不是 pick 能做的；
     余下 bias/PCF 契约（733/737/749/753/756/764/841/842）可以独立，但意义取决于拆分。
   - 透明/forwardlit（406/407/408/411/421/423）：要材质组件作者链（当前只有 Material
     基类）+ 透明段，M1c 就在这里。
   - GUI 基底 52：widget 树 parenting/measure 重构（211/212/218/232–241/249/250），
     是编辑器与托盘两条线的共同前置。
   - 脚本 26：反射身份（383，type index 而非 std::any）→ 注册/文档/模块归属一整套。
   - 资源/资产 79：prefab 实例化已在 main（PrefabInstanceComponent/expandPrefabInstance），
     需先对账；余下是 animation import/bind（460/465/493/512/513/517）与 ASTC 解码。
   - 核心运行时 25：线程模型（550/557）、stacktrace 接缝（661）、network seam（573）。
3. **可独立小项**（约 120 项）：渲染机制里的清理（361/448/449/457/491/651/652/664/
   692/703/735）、其他/一次性（135/152/610/620/644/657/714/770/775）、编辑器 crash 与
   小交互（198/204/205/477）、工具链（237 删 ImGui 子模块、104/378 窗口套件修复）。

### 自己批次留下的“后续”最优先

- **515 `7218a879e` debug 导出请求改成 per-view 帧输入**：批次 15 落的是
  `IRenderPipeline::setDebugExportsRequested`，正是这一条要删的形状——请求属于被点名的
  View，不属于 pipeline；未命中的 View 要 ERROR 且不导出。它带 5 条 PerViewDebugExportTest
  与 2 条 snapshot 用例，可直接按新上下文搬。
- **755 `a scripted window must not steal focus, and a no-focus window must not cover the
  screen`**：309af2319 的后半句（现在边缘留 96px，仍遮住一条边）。
- **770 `a stop is not a failure, so a clean close exits 0 again`**：与 309af2319 同属
  app 生命周期收尾。

### 建议顺序

1. ✅ 515（批次 18，86f8026d6）；✅ 点光选灯层（批次 19，9f9abaf38）；2. ✅ 755/770 对账后已满足（runBlocking 返回 0、
   placeNoFocusWindowAtEdge、control launch --no-focus），只剩 --window-position 可选；
   3. 阴影选灯层单独一批（先把“谁投影”做成视图包的一等输入，再谈拆分）；
   4. 资源/资产先对账再说；5. GUI 基底与脚本两条长线按需。

## 能力盘点（2026-11-21，按能力而不是按提交）

> 2026-11-22 更新：阴影采样入口已统一——spot 切片（`Common/SpotShadowSampling.slang` 单入口）、
> 方向光 normal offset 与 bias law（`directionalNormalOffsetWorld` / `directionalSlackWorld`，bias
> 以阴影纹素为单位、由 C++ 一次换算 `biasTexels = bias * resolution`）、点光 slack（`pointShadowSlackWorld`）。
> `./ya lint --only shader-source` 首次转绿。顺带修正 deferred 方向光回退值 1.0→0.0（与 `(1 - shadow)`
> 的乘法和两条 forward 路径一致）。同一批还修了生成器：slangc 失败不再静默写“已生成”记录。

判定规则：能力必须有可执行的验收（30 帧 exit=0 / 探针 31/31 / 像素或日志断言）；没有对应
构建目标或验收手段的，判“不迁”。

| 能力 | 现状（main 证据） | 缺口 | 判定 |
| --- | --- | --- | --- |
| 方向光 CSM 阴影 | 在：buildCascades / appendCascadePass / quality≥Medium 才开 | 稳定性 215/274；733/737/841/842 待做；静态帧缓存 318/698/711/718/722 | 可做，质量项分批 |
| 点光阴影 | 在：每灯 6 层 + 每灯 cube 视图 + 选灯层（bCastShadow + 稳定键 + 预算，批次 19） | atlas 层数不变量 291；三图拆分 299/307/311/843；bias/PCF 749/756；聚光路径 | 拆分暂缓 |
| 聚光阴影 | 在（批次 20，3183d6c79）：选中即渲 6 面 cube，着色器复用同一采样 | 271 切片已落（本批：三条路径统一走 `spotShadowTerm`）；766（forward Phong 阴影块位置）、265 cull slice | 已可用 |
| 透明 BLEND | 在：drawBuckets 的 transparentView + transparent lit/forward transparent pass + EAlphaMode（M1a） | 排序/双面等细节按需 | 已可用，不迁 |
| SSR | 在：SSRStage（两 pipeline 都构造），per-view 导出已由 515 收口 | Forward 侧与验收场景、708 的 registry 组装 | 可用，缺验收 |
| TAA | 两 pipeline 都在：Deferred buildTaaPass；Forward 由 ForwardFrameGraphOrchestrator::build 在 3D 颜色定稿后 append，jitter 进录制相机（2026-11-21 核实，原“未接”判断是只 grep 了 ForwardRenderPipeline.cpp） | 1 条 Forward parity 用例（图形编排需要真实 graph，暂未加） | 已在 |
| 资源导入 | 在：GltfAssetImporter / AssimpAssetImporter / PrefabInstanceComponent / ASTC 解码 | 动画绑定与归一化 460/465/493/512/513/517；zero-opacity 441；silent import errors 450；ASTC 设备端拆分 400/402/403 | 先对账再补 |
| 编辑器调试面板 | 在：catalog + tiled cards + channel switches（批次 14/15） | 小项 | 基本完成 |
| 能力开关（capability tier） | 运行时 ShadowSettings/quality 在 | 编译期 tier 不存在；521 判废 | 不迁 |
| GL / GLES / WebGL | 不构建（RHI 123 条里 85 条属此） | — | 不迁 |
| 自动化与测试设施 | 在：control server、screenshot、smoke、windowed test 目标 | 104/378 窗口套件、433/644 CI 修复 | 按需 |
| GUI 基底 | widget tree 在 | 52 条 parenting/measure 架构重构 | 长线，独立 track |

### 建议次序

1. **阴影选灯层**（点光与聚光共用的“谁投影”：每灯 cast 标记 + cube face 顺序 + view packet 里
   决定一次）；2. **Forward TAA 接入**（R-01 收尾，小）；3. **阴影质量契约**（215/274 与
   bias/PCF 一组，逐条可验收）；4. **阴影静态缓存**（纯性能，最后）；5. **资源线对账**
   （prefab/animation/ASTC 哪些已在，独立 track）；不迁 GL/WebGL/capability tier，GUI 基底
   与脚本两条长线按需。

## 聚光切片设计（271，2026-11-21，待实施）

现状：聚光靠批次 20 的 cube 路径投影（6 面/盏，正确但浪费）；阴影现已拆成方向光 2D array 与
点光 cube array 两张图（160a0b778），聚光还没有自己的图。旧线 271 的形状是：一盏聚光一个透视投影、占 atlas 一层（2D slice），
预算与 omni 分开（spot 一层、omni 六面，不能抢同一批 slot）。

**布局**：聚光作为第三张图：2D array，`min(resolution, 1024)`，层数 = MAX_SPOT_LIGHT_SHADOWS（4）。
不再需要全局层偏移常量——每张图从 0 层开始（旧树 spot base 42 与 cascade 别名的问题随之消失）。

**选择**：已完成（f16298b4c）——`selectShadowedLights` 一个纯函数服务两类，spot 按 kind 过滤、自己的预算，
矩阵由 SpotShadowMath 生成；每盏灯带 `shadowSlot`（omni 仍是 lightIndex，spot 是 0..N-1）待 GPU 侧接上。

**数据**：`SpotShadowMath`（透视 FOV=2*outerConeAngle，near/far 取灯，up 由 spotDir 构造），
每 slot 一个 view-projection；`LightInstance` 增加 spot 矩阵字段——必须 16 字节对齐（旧树踩过：
元素不是 16 的倍数会让第二盏灯起全部错位），生成头由 slang 生成链给出，C++ 侧不要手写。

**通道**：新增 `SpotShadowPass`，一个 pass 渲所有选中 spot（与 directional cascade pass 同形），
复用 `ShadowDrawHelper` 与面已有的深度格式；`ShadowFrameResources` 增加 spot face UBO。

**着色**：spot 用 2D slice 采样：若现有 cascade 的 2D array 绑定可复用（同图不同层），优先复用它 +
slot 偏移；否则新增一个 Sampler2DArray binding，需要同时改 LightPass/PhongLit/PBRForward 三处。
PCF 复用方向光的 tap 循环（把 map/texel/filter 做参数，别再抄一份）。

**前置核对**：766（forward Phong 阴影块位置）——当前树 PhongLit 在点光循环里按 instanceIndex 采样
cube，聚光已能投影；“块在 guard 里”的描述是否成立要先读 shader，不成立就判废，成立则并入本批。

**验收**：`SpotShadowMathTest`（矩阵范围/FOV/近远平面）；LightInstance 布局 static_assert；
`SpotLights` 场景 30 帧 exit=0/0 错误；截图 A/B（spot 阴影开/关）像素计数，沿用旧线“阴影覆盖
像素数”的口径；render3d 全量。

**不做**：265（cull slice 按 batch sizing）、307/311/843（三图/cube array 重构）、349（GL cube array）、
840（方向光声明与 spot map 拆分）——都排在布局重构之后。

## 阴影按类拆图（方向：用户 2026-11-21 定）

单张 52 层 atlas 是**已废弃 geometry shader** 时代的产物：它强迫三种彼此不一致的东西共用
分辨率、层预算和一种 Vulkan layout。按要求拆成三张图（299/307/311/843），并把 GL 侧一并纳入
（349 等）：

1. 方向光：2D array，resolution 一层一个 cascade（已完成 160a0b778）；
2. 点光：cube array（每灯 6 层，自己的 512 分辨率，已完成 160a0b778），**一个 SamplerCubeArray binding**，
   采样坐标 `float4(dir, cubeIndex)`，每灯 cube view 不再存在（307）；
3. 聚光：自己的 2D array（min(resolution,1024)，MAX_SPOT_LIGHT_SHADOWS 层）。

证据：当前单图下每 fragment stage 的 sampler 数——deferred light 17、PBRForward 19，都超过
Apple 的 16 上限（VUID 03016 的成因）。

已做（图片已拆）：deferred light pass（17→11 sampler，cead1c301）与 forward/Phong/PBRForward（19→13、12→6，
556008940）都改成一个 `SamplerCubeArray` 描述符，per-light cube view 已删除。
未做：三图拆分与图依赖（299/311）、GL 侧 cube array（349/385/390）、聚光 2D array 与 slice pass、
层常量从「单图 52 层」退回每图独立尺寸与分辨率。

## 渲染档位方向（用户 2026-11-21 提，待批准条款见 architect/domains/render.md）

主 feature 线只维护 Vulkan 1.4；wasm/WebGL（小程序）需要的 tier 不再以隐式静态/动态分支存在，
而是「RHI 单一契约 + 共享层 + 上层 profile 表（frontier/compatible）」：共享层零 tier 判断，
能力差异只经 `RenderCapabilities` 在构造期决定用哪条 pass/变体。参考 Godot 的 renderer 划分。
本条不立刻引入第二个 renderer：先把阴影拆图这笔做完（它本身就是共享契约的提取），profile 边界
与门禁（grep + review）先立，等真正有第二个驱动/档位需求再填 profile 行。

## 先后次序（2026-11-21 定）

只维护 Vulkan 1.4 作为主 feature 线；旧 main 为 wasm/WebGL 做的 tier 实现按「待找回的档位」处理，
不在本轮实现，也不在恢复时以 `#ifdef` 形式搬回来。

1. **现在**：把已经开工的共享契约类批次做完——阴影三图拆分 + 图依赖、聚光 slice、bias/PCF 契约。
   它们定义公共层的形状，等两套渲染关系都在时再改，代价翻倍。
2. **恢复时并行**：每一笔 feature 在 track 里标 `shared` / `tier` / `obsolete`；`tier` 项只记录
   （oldmain hash + 语义 + 落到哪个 profile/pass），不实现，汇总成 compatible renderer 的待办。
   门禁：共享层出现 `EMSCRIPTEN/WEBGL/GLES/TIER` 或后端名即红。
3. **触发点 = 找回 GL/webgl/wasm 那一批**：先让 GL 有可构建 target 与 `RenderCapabilities` 条目，
   再按 profile 表恢复（一行 profile + 独立 pass），旧 tier 分支逐条转成 profile 选择或独立 pass。
4. **compatible renderer 不预建**：它在第 3 步里随 GL 目标一起成型；没有第二个可构建 target 之前，
   写它就是不可验证的抽象。

参考：Godot 在项目创建时选 rendering_method（Forward+ / Mobile / Compatibility）与驱动，选择落在
renderer 实例，资源/场景/材质 API 不变；UE 的 shading model 是材质级枚举（MSM_*），编译成
permutation，desktop/mobile 是不同 renderer 但共用 RHI 与资源/材质层。对应到本项目是三条独立的轴：
驱动能力（RHI seam）、档位 profile（pass 集合与变体）、材质 shading model（已有 MaterialType/EXT-01），
不要把档位选择塞进材质或资源模型。

补充（用户 2026-11-21）：档位差异最集中的地方是**采样原语**——GLES/WebGL2 没有 cube array，
sampler 数组只能常量索引，所以“一个 cube array + w 索引”是 frontier 的写法，compatible 要逐面/
常量索引。共享层因此只共享阴影因子的数学、选择结果、矩阵与层号；采样访问收敛到每个 shader 的
一个具名函数（`sampleShadowCubeArray`），由档位变体替换。见 RENDER-EXT-03。

## 聚光阴影验证与光照数据单源化（2026-11-22）

### 验证场景

自建 `Example/PerfLab/Content/Scenes/SpotShadowProbe.scene.json` 与 `SpotShadowProbeNoCast.scene.json`：
地面 + 一个立方体遮挡物 + 一盏聚光（`_type: 1`，外角 22°，无方向光），两份只差 `bCastShadow`。
用 `./ya rg`（玩家相机）截图，看像素而不是看日志。

### 修掉的缺陷 1：没有方向光时聚光阴影一次都不渲染

- 现象：`bCastShadow: true` 时整片聚光消失（mean 1.47 / max 27，只剩环境光），关掉投影反而正常（mean 21.97）。
- 定位：`BasicShadowMapTechnique::appendGraphPasses` 只在 `directionalEnabled()` 时调用
  `_directionalPass.appendGraphPasses`，而聚光切片渲染写在该函数末尾 → 场景没有方向光时
  聚光影子根本不进图；未渲染的切片从未清零（采样得 0 深度），于是"整片被遮挡"。
- 修复：拆出 `DirectionalShadowPass::appendSpotPasses`，技术层独立调用（自带 skinning buffer
  import 标签，避免与级联路径重复标签）。
- 验证：deferred mean 20.69、forward 20.93；与不投影（21.97）的差集中在 26760 px（0.726%），
  bbox (1129,753)-(1430,925)，即立方体在地面上的那块投影，方向和聚光方向一致。

### 缺陷 2：`farPlane` 兼职两种含义（用户指出的数据模型问题）

- `farPlane` 同时是"光的作用距离"和"阴影采样开关"。`DeferredFrameResourceSet` /
  `ForwardLitPasses` 用 `bShadowed ? farPlane : 0` 填它，而 `bShadowed` 来自 **cube** 选择，
  聚光被明确排除在 cube 选择外 → 每盏投影聚光的 `farPlane` 都被写成 0（日志：
  `SPOTINST i=0 slot=0 farPlane=0`）。
- 今天的直接后果：前向 Phong 的 cube 比较没有 `farPlane <= 0` 提前返回，`closestDepth *= 0`
  让**不投影**的点光/聚光整盏被吃掉（forward 关投影时 mean 0.32，全黑）；PBRForward 有提前
  返回所以没暴露。deferred 恰好没有用 farPlane 做距离，才侥幸没炸。
- 结论：不是补一个 guard 就够，是字段含义要分开。

### 数据单源化（已落地，2026-11-22）

> 方向：一份光数据只有一个持有者、一个写入点。提案里的 `SpotShadowSet` 侧表没有采用——矩阵是
> 这盏光自己的几何，放进侧表才需要靠槽位反查回来。

1. `LightInstance` 自带 `LightShadow { viewProjection, texelSize, bias, mapIndex }`：`mapIndex`
   是聚光切片或 cube 序号，`-1` 表示这盏光没有图。`range` 只表示作用距离，与“有没有阴影图”
   彻底分开，`calculateLightInstanceShadow` 只看 `shadow.mapIndex`。
2. `LightData` 只剩方向光与实例数量（前向是实例），`spotMatrices`、`spotShadowTexelSize`、
   `pointShadowTexelSize`、`spotBias` 全部删除。
3. 槽位由 extractor 一次写进 `SceneLightShadow`；`DeferredFrameResourceSet` 与两处
   `ForwardLitPasses` 的回填循环删除，fill 只补管线侧持有的 texel size 与 depth slack。
4. 手写的 `FrameContext::LightInstanceData` 镜像删除（连同没人读的 `shadowView[6]`、
   `shadowProjection`），`ViewRenderData::lightInstances` 直接用 `SceneLightInstanceData`；
   前向 `postContext` 里只写不读的 6 盏灯拷贝一并删除。
5. 三份 shader 的 `LightInstance` 收进 `Common/LightInstance.slang`。codegen 原先只让同一 batch
   内的 owner 持有定义、跨 batch 一律发 alias，而 Common 与 render3d 是两个 batch，于是 Common
   头里没有结构体、消费方又 alias 过去，编译必然失败。现在跨 batch 的声明由每个消费方按自己的
   反射布局各自生成，batch 内仍只有 owner 定义一份。

验证：309 用例通过；`shader-source` / `shader-headers` 检查通过；`SpotShadowProbe` 在 2940x1608
下 cast-on mean 20.11、cast-off 21.37，差 33382 px（0.706%），bbox (1301,841)-(1638,1033)，与
修复前 2560x1440 的 0.726% / 同位置吻合（按窗口比例换算一致）。

### 仍待做（2026-11-23 重排）

已核销：binding 拆分已落地；`automation.shadow.bias` 到不了管线是我把配置多套了一层，不是第二
真源；诊断已补，并在同日换成反射驱动（见下节），不再维护键表。

1. ✅ **`SpotLightComponent` 独立**（已落地，2026-11-23，见下节）。
2. ✅ **自动化覆盖的静默面收敛**（已落地，2026-11-23）：改由反射字段驱动文档，取用清单从
   engaged 的 optional 字段导出，未知键由序列化器点名；见下节。
3. ✅ **方向光壳不再有手写镜像**（已落地，2026-11-23，见下节）：`FrameContext::DirectionalLightData`
   删除，View 只持有 `DirectionalShadowMath::CascadeData`，各 fill 现场构造生成类型。
4. ✅ **阴影选灯层对账**（已对账，2026-11-23，见下节）：聚光走同一个 `selectShadowedLights`
   入口（`kind=1` 过滤）；285/289/293 已恢复，271 在本线其实已落地；263/265 需先有 large-batch
   探针与 parity 门禁才能验，暂不动。
5. **阴影质量契约**：215/274 稳定性，bias/PCF 组（733/737/749/753/756/764/841/842），逐条可验收；
   `biasTexels` 已统一，先对账再挑。
6. **阴影静态缓存** 318/698/711/718/722：纯性能，最后做。
7. **资源线对账**（独立 track）：prefab 实例化已在 main 待核；动画绑定 460/465/493/512/513/517；
   ASTC 400/402/403。
8. **分支落地**：本线 = main + 4 提交，可 ff 合入；`feature-lines.tsv` 的 status 停在 11-19，需按
   能力核验一次。

### 阴影选灯层对账（2026-11-23 对账结论）

聚光和点光共用同一个入口 `selectShadowedLights<Capacity>(candidates, budget, kind)`：两边都是
「cast 标记 + 稳定键排序 + 预算截断」，差别只在 `kind` 过滤（点光 `kind=0`、聚光 `kind=1`）与两个
独立预算（`getEffectivePointLightCount()` 对 `MAX_SPOT_LIGHT_SHADOWS`，一个 cube 一个 slice，本就
不能共用一个槽池）。`prepareView` 是这个决定的唯一写入点，shadow pass 与灯缓冲都只读它。

逐条结论：

- 285/289/293（谁投影由关卡决定 / cube 面由选择决定 / 决定只做一次发生在 view packet）：已在
  本线恢复，对应 `bCastShadow`、`PointShadowSelection`、`Extractor::prepareView`。
- 271（聚光拿自己的 shadow slice）：本线已落地——`shadowedSpots`/`spotShadowMatrices`、
  `DirectionalShadowPass::appendSpotPasses`、`SceneLightInstanceData::shadow.mapIndex` 按 slot 写。
  台账 `feature-lines.tsv` 的 pending 是旧版状态，不是缺口。
- 263（点光 indirect draw 默认开）与 265（cull slice 按 batch 定容，不用 4096 常量）：当前分支仍是
  `pointLightUseIndirect=false`、`POINT_SHADOW_MAX_DRAWS_PER_FACE=4096` 固定容量。这两条的正确形态
  在 oldmain 上依赖一个 large-batch 探针（单 cube face 4200 casters）与 `run_point_shadow_parity.py`
  门禁，本线没有这两个脚手架；在没有它们之前做，只能改完就说「看起来没坏」，因此暂不做，等阴影
  静态缓存（计划 6）一并把探针建起来再取。
### 方向光不再有手写镜像（2026-11-23 落地）

`FrameContext::DirectionalLightData` 是生成 `DirectionalLight` 的手写镜像：`direction/color/intensity`
抄自 `SceneDirectionalLightData`，级联矩阵与 `DirectionalShadowMath::CascadeData` 同构，另有三个
没人读的 `view/projection/viewProjection`（`viewProjection` 只喂给 `payload.frameUBO`
的 `directionalLightMatrix`，而那份 frameUBO 只被读 `lightInstances`，不整体上传）。

没有采用「alias 一个生成变体」的做法：`DirectionalLight` 在三处 shader 各自声明——`PBRForward` 叫
`dir`、`PhongLit` 叫 `direction`、`DeferredRender/LightPass` 尾部四个字段顺序还不同；任选一个当 CPU
载体，另两处仍要逐字段重映射，且它包含 `shadowFilter/shadowTexelSize/biasTexels/normalBias` 这类管线
持有字段，塞进 View 就是新的第二真源。改为删掉镜像，让每层持有自己真正的数据：

- `ViewRenderData::directionalCascades` 直接用 `DirectionalShadowMath::CascadeData`（`buildCascades`
  的返回类型），`prepareViewLights` 只算相机相关的级联适配。
- 方向/颜色/强度从 `sceneSnapshot->directionalLightSource` 读：`extractView` 里那三行拷贝删除，
  与 `LightInstance` 一役同一条规则——Scene 数据只存一份。
- 三个 fill（forward PBR / forward Phong / deferred）与 shadow 上传各自就地构造生成类型，管线侧
  的 `shadowFilter/texelSize/bias/normalBias` 仍在 fill 里补。
- 连带删除：`postContext.directionalLight`/`bHasDirectionalLight`（只写不读）、
  `BasicShadowMapTechnique` 里给 frameUBO 写 `directionalLightMatrix` 的死写入。

验证：`ya-testing` 全量构建通过；渲染/阴影/自动化 179 例 173 PASS，6 个失败与 main 的 40-FAIL 基线
逐条一致。同机同尺寸截图：forward 2560x1440、deferred 2048x1536 与改动前 `image-diff` 均为
identical（0 px）。4 级联路径单独验：`shadow.directionalCascades=4` 对关闭阴影差 611097 px
（16.577%，bbox 贴地面带），雪地阴影与自遮挡成像正常。
### 自动化覆盖改由反射字段驱动（2026-11-23 落地）

原诊断补丁（35 个键的平行表）被否：键表与加载器是两份真源，加一个键要改两处。改为用反射描述
文档——键存在是因为字段存在。

- Core 补 `std::optional<T>` 字段支持，形态照容器扩展：`OptionalProperty.h`（`IOptionalProperty` +
  `OptionalProperty<T>` + 注册表）+ `PropertyOptionalHelper::tryRegisterOptional` 挂进
  `YA_REFLECT_FIELD` 注册宏。序列化：空 → null，有值 → 交给内层（标量 / 枚举 / 类 / 容器都走）；
  反序列化：null → reset，有值 → emplace 后按内层类型读。optional-of-container 顺带注册内层容器扩展。
- 枚举名解析改为大小写不敏感（`parseEnumName`）：配置写 `"low"`，C++ 枚举名是 `Low`；未知名字在
  optional 分支先校验，失败就不落覆盖（不把默认值当成用户给的值）。
- `AppAutomationShadowOverrides`、`EShadowQuality::T`、`EShadowFilter::T` 就地反射；文档结构体只在
  `AppAutomation.cpp`（smoke / screenshot / profile，shadow 直接复用覆盖结构体）。35 键表与
  `describeShadowOverrides` 删除。
- 取用清单不再手写：walk 反射文档里 engaged 的 optional 字段得到键名，清单不会与 schema 漂移；
  未知键由序列化器点名 `Property '<类>.<字段>' not found`。
- `profile.*` 从 `Profiling.cpp` 移入 `applyStartupOverrides`：同一份文档只解析一次，避免两处各自
  反序列化造成重复告警；`profiling::applyAppOverrides` 删除。
- 语义保留：CLI 优先、非法值告警并忽略、范围钳制（resolution 128..8192、cascades 1..3、
  `maxPointLightShadows ≤ MAX_POINT_LIGHTS`、depthRangeMultiplier ≥ 1）集中在 sanitize。
- `frame` 字段用 32 位：`uint64_t` 没有 JSON 标量 facet，而补注册标量 facet 会改变场景 resave 基线
  （如 `SkyboxComponent::authoringVersion`），不在本次范围；帧号 32 位足够。

验证：新增 `OptionalSerializationTest` 6 例（空 / 有值 round-trip、显式 null、缺键不动、枚举名或整数、
未知枚举名不生效）；`AppAutomationConfigTest` 6 例 + 容器 26 例 + 审计与重存基线，合计 48 PASS；全量
release 2109 例 2066 PASS，失败集与 40-FAIL 基线逐条一致（无新增）；`./ya lint --only asset-fields`
PASS；真实运行四种文档形状（正常 / 拼错 / 多套一层 `automation` / 显式空）分别给出取用清单、逐键点名、
结构告警 + 未知键、none taken。

后续（未做）：给 int64/uint64/uint16 等补 JSON facet 能顺带消掉审计里 `Class 't' not found` 噪音，
但会改动所有含这类字段文档的 resave 文本，需与基线一起更新，单独一笔做。

### `asset-fields` 门禁已恢复（2026-11-23 落地）

背景（2026-11-23 发现）：`./ya lint` 的 `asset-fields` 行在 main 上就注册了
（`Script/ya_tools/checks/__init__.py:144`），移植版检查脚本 `Script/ya_tools/checks/check_asset_fields.py`
也在，但它驱动的审计用例 `Engine/Test/Source/Core/ReflectionAssetFieldAuditTest.cpp` 只存在于
`agent/uaw2`、`oldmain`、`refactor/script-architecture`、`refactor/script-control` 四个分支，从未合进
main。任何一次**新鲜的** `ya-testing` 构建跑这一行都必然 FAIL（gtest 报 0 个用例）；此前 PASS
只是因为 11-06 旧二进制带着该用例。

恢复方式（不取旧分支哈希）：手工重建 `Engine/Test/Source/Core/ReflectionAssetFieldAuditTest.cpp`
（249 行），按 main 现有 loader 接口核对。关键点：

- 审计取的是 loader 自己的话（数 `Property '<type>.<field>' not found` 行），不是第二份 schema。
- `FDerivedManifest`/资产引用获取需要身份源：fixture 必须持 `test::FPathIdTestResolver resolver_` +
  `test::FPathIdTestScope resolverScope_{&resolver_}`（同 `ReflectionSceneResaveBaselineTest.cpp`），
  否则无 path 解码 fault（`makeTypeOps<FDerivedManifest> → createMesh` 崩溃）。
- suite 名必须保持 `ReflectionAssetFieldAudit`：门禁过滤 `ReflectionAssetFieldAudit.*`，改名会 0 用例
  且 exit=0 假绿（测试内已加注释防回归）。
- `YA_ASSET_AUDIT_ROOT`/`YA_ASSET_AUDIT_MANIFEST` 支持指向别的树/显式清单；`--self-test` 走 scratch 文档。

验证：`./ya lint --only asset-fields` PASS 1/1（1.2s）；用例输出 `asset field audit: 0 not found
across 43 documents`（43 = 28 .scene.json + 12 .yaui.json + 3 .yatileset.json），1 test PASS 334ms。

两类已知噪音（不计入计数，如实记录）：6× `Class 't' not found in registry`（
`Example/2DRpgPrototype/Content/Scenes/PhysicsScene.scene.json` 的 3 个 `Collider2DComponent` × 2 字段
`categoryBits/maskBits`，uint16_t 未注册 JSON facet，值恰为默认值故无行为差，属反射注册表缺口单独
任务）；9× `cannot load prefab <uuid>`（`SceneSerializer.cpp:407`，harness resolver 不映射 prefab
UUID，测试装置限制）。

### SpotLightComponent 独立（已落地，2026-11-23）

`PointLightComponent` 只剩点光该有的四个字段（color/intensity/bCastShadow/farPlane）。
`SpotLightComponent` 单独一个类型，多出 `_innerConeAngle/_outerConeAngle`；`_type`、
`_constant/_linear/_quadratic`、`nearPlane` 全部删除（前者是类型标志，后四个没有任何着色器读）。

- `kind` 由组件类型决定：extractor 两个 view 各写一次（点光 0、聚光 1），合并后仍按 entityId
  排序，光的顺序不变。
- 近平面不再是作者属性：`SceneLightInstanceData.nearPlane` 固定 0.1，cube 面与聚光切片共用。
- 场景 4 份（SpotLights、HelloMaterial、两个 probe）按类型改写；编辑器加 `Spot Light` 预设；
  灯光 companion、自动化详情、`findFirstPointLightPosition` 同步。

验证：309 用例；GUIWorkbench 构建通过；`./ya run-editor HelloMaterial -- --exit-after-frame=1`
exit=0；SpotLights 3 盏聚光改前后逐像素相同（mean 26.82，0 px）；SpotShadowProbe 差 46 px
（0.001%），集中在阴影 bbox (1301,853)-(1638,1033)，即 `nearPlane` 0.3→0.1 的阴影边缘位移。
`ya-testing` 全量 1610 OK / 4 FAIL，4 个都在 GUI 主题/停靠套件，GUI 源码与测试相对 main
零差异（属 main 现状）。

### binding 拆分（已落地，2026-11-22）

deferred 的光数据从一个 `LightData`（方向光 + 标志 + 另一个 buffer 的长度）拆成一个类别一个
binding：1,0 是 `DirectionalLightState`，2,0 是实例存储缓冲，长度用 `GetDimensions` 取
（这个 Slang 版本没有 `.Length`）。前向两条路径保持“一个 binding 装全部光数据”，两条路径
各自内部一致。

### 与 main 的画面差异（已核对，不是回归）

同一场景同一窗口下，main 上 SpotLights mean 60.69、本线 26.82（72.7% 像素不同）。看图为证：
main 是一块匀亮的灰面加一团糊在后墙上的光斑，聚光没有锥形；本线是三块有边界的聚光光池
（蓝、橙、绿）。也就是说差异来自锥形衰减与聚光阴影开始生效，本线是对的。

自动化阴影覆盖（2026-11-22 查清）：不是第二真源，是我把配置写错了一层——文档名本身就叫
automation，键在顶层 `shadow.*`，再套一层 `automation` 就查不到。按正确格式实测：关方向光与点
光阴影 mean 26.82→7.51（72.4% 像素），`shadow.bias=0.05` 差 0.245%。真正的缺口是静默，已补：
启动时一行 INFO 说明实际取到了哪些覆盖，根上多一层 automation 对象、或 shadow 下有未知键都会
WARN 点名。

### 全量测试基线：release 模式 40 FAIL 是 main 现状，不是本线回归（2026-11-23 查清）

重建后的 `ya-testing`（release）全量 2103 用例有 40 项失败。曾怀疑跨 dylib ABI 偏斜，用
`./ya b ya-testing -- -r` 强制重编整个依赖闭包（全部 dylib 时间戳刷新到同一时刻）后仍 40 FAIL，
该假设否决。决定性对照：在**纯 main checkout**（`/Users/mark/1/craft/ya`，未含本线任何改动）上
分别构建 debug 与 release 两种配置的 `ya-testing`：

- main **debug** 全新二进制：CountingAllocatorTest 6/6 PASS、GUIHeadlessHost 1/1 PASS、
  ScriptBindingTest 9/9 PASS。
- main **release** 全新二进制：CountingAllocatorTest 3/6 FAIL、GUIHeadlessHost 1/1 FAIL、
  ScriptBindingTest 5/5 FAIL —— 失败集合与本线 release **逐项一致**。

结论：这 40 FAIL 由 **release 构建模式**引起，在 main 自身同样复现，与本线 33 文件改动无关
（失败模块 GUI/Core/Script/Reflection 相对 main 逐字节相同）。此前记录的“1610 OK / 4 FAIL”基线
是 11-06 旧二进制（测试集更小）；当前 2103 用例集下 release 的真实状态就是 40 FAIL。

附带发现：该 gtest 二进制失败时**退出码仍为 0**（判绿只能靠 SUMMARY 行，不能靠 exit code）；
`asset-fields` 门禁脚本正是解析 SUMMARY 行，因此不受影响。后续全量回归请以 **debug 配置**为准，
或把 release 的 40 项当作 main 已知红。

### 台账对账与分支落地（2026-11-24）

feature-lines.tsv 的 status 停在 11-19，与代码差两周，按能力核验一次再谈「还剩多少」。
判据是「现树有没有」，不看 hash：渲染线 pending 40 → 25，阴影线 pending 34 → 18。

- **covered（旧线提交是目标设计，能力已由后续重写实现）**：749/753/756/764/766/841/842/843、
  299/307/311（三图与 cube array）、411/421/423（forwardlit 与透明）、255–262（debug-export 链，
  批次 14/15）、462/515/694/696（MSAA 死开关、debug-export 改 per-view、矩阵 mul）、168、214。
- **dropped（当前构建验收不了或抽象不存在）**：333（改名跟随，命名已不同）、521（capability tier
  抽象不存在）、840（方向光与 spot map 已自分）、291（atlas 层数随切片批次，不单独做）。
- **仍 pending**：213（跨级联 blend）、215/274（级联稳定）、263/265（缺 large-batch 探针与 parity
  门禁）、318/698/711/718/722（静态缓存）、733/737（bias 语义），以及 R7 收尾小项
  （186/329/356/361/412/442/445/448/449/457/491/626/633/634/639/651/652/664/692/693/695/703/
  735/736/800）。

749/753/756/841/842 这批在旧线是目标设计、不是可 pick 的提交，本线已由 0ba4de391 统一实现；
再按 hash 找一遍是白做。反过来 361（viewport Y toggle）和 213（级联 blend）确实还在，别当成已覆盖。

### 批次 20 落地（2026-11-24）

feat/feature-recovery 的 13 笔按现状合入 main（不重排）：光照数据与聚光成一等公民、自动化覆盖
由反射驱动、门禁恢复、计划文档。tag recover/20-light-data-end。

基线（debug，macosx/arm64，d01ea0e29 + 本笔文档）：**2109 例 2109 PASSED，0 FAIL，4 disabled**，
28.5s。release 的 40 项仍是 main 已知红，不进判据。gtest 失败时退出码仍为 0，判绿只看
SUMMARY 行——这条陷阱本轮已复述，后面别再拿 exit code 当证据。

### 静态阴影缓存判废（2026-11-24）

oldmain 上这组是 5 笔，都实现了：

- 87b7e74b0 给 view packet 加阴影输入签名，签名相同就导入已有图、不追加 pass
- 168dd1288 把相机加进键（级联按相机拟合，漏了它会出现地面发黑）
- fddc4c9fe 改成每张 atlas 一个键
- 070128e38 级联深度窗口取投影物实测范围（见下一节）
- f44f7e823 键里带槽位，不能只有灯

**结论：不做 318/698/711/722。** 按 atlas 拆开看收益：点光、聚光图只跟灯和投影物
有关，相机移动也能命中；但方向光 CSM 按相机拟合，相机一动必重录。再加上蒙皮骨骼
进了键，场上有动画 NPC 就失效。所以它是「灯和投影物静止」时的省电优化，不是
常规游戏帧的收益。评测场景是一堆固定夹具+固定箱子，才对它有利。

**将来若要做，两个已知坑别重犯：**
1. 方向光那张图的键必须含相机拟合结果，否则移动相机后会拿旧窗口的图做比较，地面发黑。
2. 投影物那部分的键不能依赖 draw 顺序（bucket 按相机距离排序，序列一进键，相机一动就失效）。

### 级联深度窗口取投影物实测范围（2026-11-24）

深度轴原来来自级联球再乘 10 倍：near=半径/10、far=半径×3×10。球界的是接收者，
光眼又在级联上游，近平面于是落在场景中间，上游投影物静默不投影；远平面只放大空区。
现在窗口 = 所有投影物世界 AABB 在光轴上的投影范围，光眼放在最近投影物上游 0.1，
级联之间只差半径。`directionalDepthRangeMultiplier` 随之删除（字段/配置键/automation/
编辑器滑条/用例），留着就是一条不再生效的开关。

视觉 A/B 已做（4 级联，Lights_50 同一帧）：改动前盒子没有接地阴影，改动后出现柔和接地
阴影，热图变化集中在阴影覆盖区且平滑无噪点。缺的正是被近平面裁掉的那批投影物。
Sponza 那一帧全黑与该笔无关——该场景的 Sponza 实体没有组件，本身是空场景。

### 纹素对齐曾经是空操作（2026-11-24）

`87a423d6c` 把阴影视锥盒挂在相机上，注释说锚点对齐了纹素；实际那段代码对零取整——盒子先被
挪到相机，相机在光空间正好是 (0,0)，再对 (0,0) 做 floor 恒为 0。所以对齐从未生效，盒子每帧
跟着相机连续移动，贴图每次都落在不同的亚像素位置。相机一动阴影就爬，正是 oldmain 当年修了
很久的那类症状。

现在原点取「相机在光空间基向量上的坐标，量化到整纹素」，只随位置整纹素跳变；z 仍从光眼量起，
near/far 语义不变。两个用例锁住：亚纹素移动 401 次采样只落在不超过 5 个格点、间隔正好一纹素；
整纹素移动时裁剪空间位移正好是 texel/radius。两条用例在旧代码上都判红。

## 光照强度没有统一的单位（2026-11-24）

现象：场景里方向光「不亮物体」，点光源亮。

量化：同一帧，方向光取白色强度 1 时画面均值 98.71，取黑（0.114 灰）时 93.64——太阳只贡献 5%；
同一场景的点光被填成 `color = 300`（`radiance = color × intensity / d²`）才看得见。也就是说，
两盏灯用的不是同一个「亮」的刻度，作者只能靠把点光调到 300 来补偿。

这不是管线坏了：白色强度 30 时均值 118.56，强度 5 时 109.32、峰值 237（不裁切），逐档可测。

结论与改动：

1. `DirectionalLightComponent::intensity` 默认 1.0 改成 5.0，并在头文件写明单位（天空辐照度约为 1，
   日光要明显高于它），附上 5.0 的来源（对比黑太阳，20.8% 的像素变化超过 12/255）。
2. `HelloMaterial.scene.json` 里那颗方向光原本是 `_color = 0.1139`（近黑）×1.0，改成白色 ×5.0。
3. 序列化会省略等于默认值的字段，所以改默认值会重写所有含方向光的场景重存文本——
   `ReflectionSceneResaveBaselineTest` 的 8 条基线哈希一并更新（这是改默认值的真实成本，不是噪声）。

仍未解决：点光默认 `intensity = 1.0` 在 1/d² 下同样看不见，场景靠 `color = 300` 兜底。要不要给点光
也定一个刻度，属于内容约定层面的事，等有第二处证据再动。

## oldmain 最终版 CSM 是怎么压住抖动的（2026-11-24 对账）

以 `git show oldmain:.../DirectionalShadowMath.cpp` 为准，抖动被拆成六条规矩，每条都写明「哪个量必须每帧恒定」：

| # | 规矩 | oldmain 的做法 | 我们现在的状态 |
|---|---|---|---|
| 1 | 半径只许来自投影 | `frustum.radiusAt(splitFar)`，注释写明：从反投影角点取半径时，float 误差足够跨过半径量化步进，转身时 texel 尺寸跟着变 | 一致（`radiusAt`） |
| 2 | 拟合中心是相机位置 | stable 模式 `center = cameraPosition`，转身不动 | 一致 |
| 3 | 光空间旋转要缓存 | `CachedLightBasis`，方向没变就复用上一帧的 lookAt 旋转；注释：重复 lookAt 在 worldUp 奇异点附近会漂 | **不一致**：我们每帧重建 `lookAt` |
| 4 | 只对齐中心到整纹素 | 把 `lightRotation * center` 的 x/y 取整后转回世界，再 `eye = snappedCenter - dir*2r`；且明确不再调 lookAt | 一致（`origin = floor(dot(camPos, lightX/Y))`） |
| 5 | 横向窗口只取级联球 | `minimum/maximum = windowCenter ± radius`，明确丢弃角点凸包的 z 与 xy | 一致（`ortho(-r, r)`） |
| 6 | 深度窗口只跟投影物 | `casterDepthRange.min - margin .. max + margin`，**光空间 z 平移置 0**，窗口是世界单位；注释：near/far 跟着帧走就会「地面上爬满痘痘」 | 等价（eye 放到最近投影物上游），但窗口绑在 eye 上，形式不同 |

两处口径差异（不是等价改写）：

- **偏置单位**：oldmain `bias = (biasTexels * cascadeTexelWorld) / cascadeDepthRange`（世界单位 ÷ 窗口）；
  我们是 `biasTexels / resolution`（直接归一化深度）。二者只在窗口 ≈ 2×radius 时相等；窗口被投影物拉大时，
  我们的偏置同比例变大（更容易 peter-panning，不是痘痘）。
- **级联选择与混合**：oldmain 用 `viewDepth` 选级联、**没有**混合带；我们加了 10% 混合带（213）。
  `viewDepth = -view.z` 会随相机**原地转身**变化，所以混合系数、甚至主级联都会变——
  这是「原地转头也抖」在本仓唯一站得住的解释，oldmain 没有这个机制。

结论：1/2/4/5/6 我们已经和 oldmain 对齐，3（旋转缓存）与偏置单位未对齐；
而「原地转头抖」不是 oldmain 那六条能解释的，只能是级联选择/混合跟着 viewDepth 走。

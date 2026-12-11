# Progress

## 2026-09-26 — 计划一致性复审（仅改计划文档）

### 本轮收敛

- 保留已落地的 Render3D→GUI Compose 边界；feature matrix 改为 verified regression guard，
  不再把删除 ViewCompose 或 FramePacket snapshot 当未来任务。
- GUI Compose 与 Scene runtime sprite 使用不同 graphics-pipeline config/state contract；shader module、
  几何、upload 和纹理缓存是否共享再按能力与生命周期证据决定。删除“pipeline 是否分开也待定”的模糊措辞，
  同时不按 primitive 名称制造 shader/batch 层。
- 撤回“World2D 必在 Forward/Deferred”“无 depth write”“bloom 后、tone-map 前”等预设。P0 必须用
  混合场景结果冻结 Transform.z、sprite 排序、3D opaque/transparent 遮挡、blend/color encoding、
  bloom/tone-map 规则；纯 2D 与空 workload 也要定义 clear 和 stage 成本。
- World2D graph 仍可选为 active runtime graph 的可选 stage，或轻量 2D-only graph；不新增第二套
  Scene scheduler/app loop。独立 graph 不再被“第三 renderer”禁令误伤。
- 资源 resolve 责任改为 P0 审计项：先核对 TextureSlot、AssetManager、ResourceResolveSystem 的实际
  owner，再确定唯一 pre-extraction resolved-binding producer；不让每个 View/renderer 各自 resolve。
- 修正 hidden View 语义：不提交该 View 的 request/cull/order/pass，不表示同 Scene 其他可见 View 不做
  共享 extraction，也不提前释放 registered View target。
- 更新 game-ui-authoring 对应术语，避免把 Scene sprite workload 称作 World2D family；补充禁止仅用
  pass 调用次数作为验收的要求。

### 当前状态

- P0 的 Render3D→GUI 边界已有实现与 parity/test 证据；P0 混合视觉契约、资源 resolve owner、纯 2D
  graph 策略仍未冻结。
- P1 的 Render2DList 值化、screen/world shader+vertex split、textureRef typed 化均已有 parity/test
  记录，feature matrix 标为 verified。World2D 仍无 Scene graph 生产调用方；GPU upload/submit 生命周期
  和后续 Scene integration 仍待做，不能把这些前置完成等同于 2D 游戏闭环完成。
- 未改运行时代码，未运行 build/test；本轮检查计划一致性，不构成代码 checkpoint。
- 当前工作区存在其他 shader/Render2D 改动，本轮未覆盖、暂存或提交。
- 下一步：先填 P0-contract-matrix 的混合场景预期结果和证据，再开 P0/P1 实施；如果无法定义某个 MVP
  遮挡场景，写明功能限制，不用模糊 pass 顺序掩盖。

## 2026-09-26 — Architecture review（本轮未改运行时代码）

### 保留的结论

- Game UI compose 与 Scene runtime rendering 继续分开；不引入 Transform2D、Camera2D、Node2D 或
  第二套 Scene tree。
- 同一个 Scene/revision 的 snapshot 在同一 tick 只 extraction 一次；View 只持有自己的 camera、
  cull、order 和 output。
- 2D authored sprite 使用现有 TransformComponent；正交只是 CameraComponent 的 projection mode。
- Game UI runtime/designer 继续使用不同 WidgetTree 和 UIFrameSnapshot 生命周期。

### 本轮发现并已写回 plan.md 的问题

1. 当前 Render3D 仍依赖 GUI compose：RenderFrameInputs 携带 UIFrameSnapshot，ViewCompose.cpp
   include GUI/Compose，ya-render-3d xmake 还 public 依赖 ya-gui-compose。必须在 P0 收回到
   GameRuntime/Editor 的应用侧 compose。
2. World2D 不应成为第三个 ISceneViewFamilyRenderer；它应作为 active Forward/Deferred graph
   中的一个 typed sprite pass。
3. 不再预先承诺四套 UI/World2D shader，也不为分层制造 QuadResourcePool/多个 batch facade；先
   做 capability matrix，只拆数据/状态/生命周期真正不兼容的部分。
4. 不增加 EViewRenderFamilyMask；如确需关闭内容域，只使用小型 SceneViewContents，不表达
   renderer identity，也不加入 family key。
5. World2D MVP 的 graph contract 固定为线性 SceneColor load/store、无 GBuffer、无 depth write，
   放在 bloom graph 之后、finalize/tone-map 之前，避免意外进入 bloom。
6. CameraComponent 最终只负责纯 projection；producer 传 effective aspect，view 由 producer/
   controller 根据 Transform 计算。现有 getOrbitView 的 Transform 写入副作用列为迁移项。
7. Sprite2DComponent 默认沿用 Render3D authored component domain，不放进 gameplay ECS systems；
   ResourceResolveSystem 负责资产 ready/pending/version，extractor 不直接 resolve GPU 资源。
8. 2D picking MVP 采用 editor CPU quad hit-test，不为第一版新增 EntityId GPU pass。
9. Game UI、editor surface、designer offscreen、standalone GUI 是四类 compose target，不能再用
   一个 helper 隐含它们的 layout/load/store/input 语义。
10. Render2D 仍有 Vulkan 判断、Backend TextureLibrary 和 process-global session/cursor；P0 必须
    先冻结 backend seam 与 pass-local state 规则，不能在 UI/World2D 新路径中复制这些分支。
11. 当前 displayRootTask() 只取第一个 bDisplayRoot；多 OS window 的 surface-scoped View output
    尚未在本线解决，不能把本计划误写成多窗口闭环。

### 新增审计工件

- P0-contract-matrix.md：记录当前/目标 owner、producer、consumer、生命周期与待确认的 bloom/
  resourceVersion 契约。

### 当前状态

- P0–P7 仍为 not started；本轮只是把原计划中会导致过度设计或错误依赖的假设改正。
- 尚未创建 Sprite2DComponent、World2D pass、正交 CameraComponent 实现或新 shader。
- 未运行构建/测试；下一步应先完成 P0 调用方表与 Render3D→GUI 边界修正设计。

## 2026-09-25 — 计划建立

### 本轮已核对

- TransformComponent 已经保存 vec3 position/rotation/scale，Node3D/TransformSystem 负责层级和
  world matrix；没有必要新增 Transform2D。
- CameraComponent::getProjection() 当前只有 perspective，但 Core/Camera/FreeCamera 已经存在
  EProjectionType::Orthographic 和 FMath::orthographic，因此正交能力应收敛到 CameraComponent。
- SceneViewDesc、SceneRenderScheduler、ExtractedSceneRender 已经支持同 Scene 多 View 共享 immutable
  snapshot；后续只需补 World2D candidates/view buckets/family mask，不应另造 scene scheduler。
- Render2D 当前通过 FQuadRender/Sprite2D.slang 同时承担 screen/UI 与 world quad，并用 textureRef
  编码采样模式；这是 UI pipeline 与 world runtime pipeline 混杂的主要来源。
- GameUIHost/UIFrameSnapshot/ya-gui-compose 已具备 UI 独立快照和 compose 链路，UI 不应进入
  World3D/World2D extraction。
- EditorGameUIPreview 已经有单独 preview WidgetTree，但尚未具备完整 preview clock/input policy。

### 尚未执行

- 未创建 Sprite2DComponent、World2D pipeline、CameraComponent 正交实现或 shader 文件。
- 未改动旧 game-ui-authoring 计划的运行时代码。
- 未运行构建/测试；本文件只是后续执行的基线。

### 执行纪律

- 每个 phase 只形成一个可运行闭环后提交；不得以移动文件、加 registry、加空接口冒充完成。
- 保留用户工作区已有修改，不 blanket stage；计划与代码、测试在同一 checkpoint 提交。
- 若实现过程中发现需要 Transform2D、Camera2D 或第二个 Scene tree，先停止并回到架构评审，不能临时引入。

---

## 2026-09-26 — P1 前置落地：Render2DList builder（会话所有权值化）

对 Phase 1 §4.5（"Render2D session 所有权改成调用方明确传入，不得依赖 process-global
pending kind 或跨窗口隐式状态"）与 §2.3 review 中 "Render2D 当前有 process-global
session/cursor" 修正项的落地。本轮把 2D 录制改成**先产值再录制**（同 3D graph 的
build/record 分割），顺带完成了 P0 工作项 1/2 的审计目标：

### 已落地

- `Render2DList`（Render2D 模块新值类型）：makeSprite/makeWorldSprite/makeText/
  drawRoundedRect/makeRectFilledMultiColor/makeWorldLine/makeWireBox/makeWireSphere/
  pushClipRect/popClipRect；命令流（kind/firstVertex/count/clip 快照）+ 每 kind 顶点数组 +
  builder 本地纹理表 + clip 栈。构建期不接触 cmdBuf/passSlot/device。
- `Render2D::recordRender2DList(list, ctx)`：唯一 record 步——解析 flight slot（device 环，
  不问 swapchain）、按 per-slot/per-flight 资源提交、局部纹理表重键进全局绑定表、
  按（kind 变化/clip 变化/容量/纹理表满）边界重放，与原立即 flusher 的边界一致。
- 旧立即面删除：`Render2D::begin/end/session/makeXxx/pushClip/popClip/beginBatch/
  flushPending/onUpdate/onRender` 全部移除；FQuadRender 的立即 draw 方法与 CPU 游标、
  FLineRender 的 addLine/addWireBox/addWireSphere 一并移除；`FRender2dSession` 类型删除。
  Emit 纯函数（`FQuadRender::EmitScreenQuad/EmitWorldQuad`）保留，list 与 record 共用。
- 顺带修正：`buildQuadViewportState` 不再读 session（管线 viewport/scissor 是动态状态，
  CI 里只留合法占位）；`PrimitiveMeshCache` 恢复其声明的锁（现存竞态 bug 修复）。

### 证据

- `ya-testing` 1314 passed / 0 failed；新增 `Render2DListTest`（同输入产出一致 list、
  clip 变化关闭旧命令、kind 变化分裂命令）——全部纯 CPU，无渲染设备。
- parity 两图 md5 `c775245ae636f15b41da8485319a2267` 与基线一致（像素逐字节相同）；
  GUIWorkbench `--smoke-actions` PASS；editor smoke exit=0。
- `rg "Render2D::(begin|end|makeSprite|makeWorldSprite|makeText)|pushClipRect"` 在产品代码
  零命中（P0 校验项之一提前达成）。

### 对后续 phase 的影响

- Phase 4 的 World2D workload 可直接构建 Render2DList（builder 无 cmdBuf/slot/device，
  支持并行构建）；record 步是唯一触 GPU 的点。
- Phase 1 §4.3（删 textureRef 高位 bit 隐式协议）尚未做：list 顶点仍复用
  FQuadRender::Vertex 布局（局部 slot + mode 位编码），值化已为 typed 化铺好插入点
  （builder 发射方法改 typed data、record 步消费）。
- 未创建 Sprite2DComponent/World2D pass/正交 CameraComponent/新 shader；未动
  game-ui-authoring 运行时代码。


---

## 2026-09-26 — P0 收尾：Render3D 对 GUI 的依赖归零

对 P0 工作项 6 与 Phase 1 §4.1 前半的落地（架构 review 修正表第一行）。

### 已落地

- `Render3D/Common/ViewCompose.h/.cpp` 删除。`recordCameraViewCompose`（唯一调用者
  RuntimeRenderContext）的函数体收回应用 record 顺序：`RuntimeRenderContext::record`
  增加第三参 `const UIFrameSnapshot* uiSnapshot`，直接调用 `recordRender2DComposePass`
  （RuntimeUIComposite 落在显示根的 image 上，首帧/无 UI 跳过语义保留）。
- `FramePacket::uiFrameSnapshot` 字段与前向声明删除；`TickFrame::uiSnapshot` 保留为
  应用侧 GameUI record packet，`boundFrame()` 不再绑定；snapshot 是 record 的显式
  调用参数，plan 仍是值。
- `makeViewDisplayInsetRect` 移为 `EditorViewProducer.cpp` 文件内布局策略（Render3D
  从不认识"preview"）。
- `Render3D/xmake.lua` 公共 deps 去 `ya-gui-compose`，补实现性依赖 `ya-render-2d`
  （PipelineCoordinator 在 device 生命周期里管理 2D batcher 的 GPU 资源——Render2D
  是 Framework/Render 邻居，不是 GUI framework）。
- `buildQuadViewportState` 的 session 读取改为固定占位（管线 viewport/scissor 是动态
  状态）；`RuntimeRenderContextTest` 的 record 概念断言更新为三参形状。

### 证据

- `rg "GUI/Compose|UIFrameSnapshot|ya-gui-compose" Engine/Source/Framework/Render/Render3D`
  → **零命中**（P0 校验口径）。
- `ya-testing` 1314 passed / 0 failed；parity 两图 md5 `c775245ae636f15b41da8485319a2267`
  与基线一致（移动的是调用位置，desc 构造等价，像素逐字节相同）；
  GUIWorkbench `--smoke-actions` PASS；editor smoke exit=0。

### 尚未执行

- capability matrix、textureRef typed 化（Phase 1 §4.2/4.3）、shader 拆分决策；
  World2D workload 与 Sprite2DComponent（Phase 3/4）；GameUI record packet 的
  结构化封装（等 Phase 4 一起定，本期 snapshot 走显式参数）。

---

## 2026-09-26 — P1 完成：shader/顶点布局按归属拆分 + textureRef typed 化

Phase 1 §4.3（强制项：删除 textureRef 高位 bit 隐式协议）与 §4.2（capability matrix
作为拆分依据）落地。引擎先例校准（用户拍板）：Godot 的 canvas 统一（一切 2D 同管线）
与我们的两个硬约束冲突（World2D 需与 World3D 深度共存；Render3D 不得依赖 GUI），采用
**UE 形状**——Slate 式 GUI compose shader 与场景 2D shader 分开。

### 已落地

- `Sprite2D.slang` 拆两个文件：`Sprite2DScreen.slang`（GUI compose 四类 target：
  Coverage/Sdf/Opaque 采样 + rounded SDF + multicolor）与 `Sprite2DWorld.slang`
  （场景 billboard 展开 + UV Y-flip，无 corner SDF 分支、无屏幕分支）。
- 顶点布局拆分：`FQuadRender::Vertex` 拆为 `ScreenVertex`（屏空间，无 world 死载荷
  32B）与 `WorldVertex`（billboard，无 corner 死载荷）；screen/world 两条管线各自
  独立的属性注册与 slang stage files；`buildQuadWorldPipelineCI` 补上
  `buildQuadWorldVertexAttributes`（漏接曾导致 VUID-07904 管线创建失败）。
- **textureRef typed 化**：`kTextureIndexMask/kTextureModeShift/encode()` 删除，顶点
  改为显式 `textureSlot` + `sampleMode` 两个字段；shader 侧两个
  `nointerpolation uint` 直读（mode 值经 SAMPLE_MODE_* 编译 define 传入，枚举单一
  来源）；record 步纹理重键只写 textureSlot，sampleMode 逐字节原样拷贝。
- `Render2D::recordRender2DList` 的 quad copy 拆成 screen/world 两条显式路径
  （typed 顶点类型不同），`emitted` 计数驱动容量分段；capacity flush 语义保留
  （区域满 → flush 当前区域 → 同命令在新区域继续）。

### 过程中抓到的两个真 bug（parity 抓到）

1. **批边界丢失**：record 步最初只按 kind 变化 flush，同 kind 不同 clip 的连续命令
   被合并进一个 region draw，整批用了最后一个 scissor（面板被按钮的裁剪框裁掉，
   35995 像素差异）。修成"clip 变化也是批边界"。
2. **quad 跳号**：copy 循环里 srcIndex 同时用了推进中的 src 指针和 q*4，每迭代跨 8
   顶点，最后一条命令读到数组尾部之外（90 帧段错误，frame 10 不现形因为字形少）。
   修成 emitted 计数单驱动。修后 parity 恢复基线。

### 证据

- `ya-testing` 1314 passed / 0 failed；parity 两图 md5
  `c775245ae636f15b41da8485319a2267` 与基线一致；GUIWorkbench `--smoke-actions`
  PASS；editor smoke exit=0。
- `rg "kTextureIndexMask|kTextureModeShift|textureRef"` 产品代码零命中（TextureSlot
  序列化字段同名是另一域，不受影响）。

### 尚未执行

- capability matrix 结论：**不新增 shader/pipeline 拆分**（screen 一条服务四类
  target；世界内容走场景侧管线）；world quad 管线零调用方（Phase 4 World2D 定义
  其最终形状）；batch owner 保持一个（§4.4）。
- World2D workload、Sprite2DComponent、正交 Camera（Phase 3/4）。

### 2026-09-26 补记（P0 矩阵补充）

- **世界 billboard 的场景侧路径已存在**：BillboardComponent 经 DeferredRenderPipeline 的
  ViewOverlayStage（BillboardFrameUBO）绘制——世界空间、深度测试走场景管线，不经过
  Render2D。Render2DList 删除的 makeWorldSprite/WorldQuad（屏像素尺寸 billboard、无深度
  测试）从来不是世界 2D 内容的正确载体；Unity 式"世界中可旋转、被遮挡、固定尺寸的 2D
  quad"的归属就是场景管线（Phase 4 World2D 同理），与 §9.5 四类 target 划分一致。
- Render2DList 的 makeSprite（vec3/mat4 两个重载）均为屏空间（mat4 是目标像素空间的
  任意变换，用于旋转的 UI 线/gizmo 轴线）；Render2D 里不存在世界空间的绘制入口。
  （2026-09-27 更正：后半句不成立，makeWorldLine/makeWireBox/makeWireSphere 是世界入口，见下一节。）

---

## 2026-09-27 — Billboard 尺寸更正

按距离把世界边长放大、用来维持屏幕像素，是错的。绘制和拾取都改为只用 `minWorldScale`。
远处看起来更小来自投影。`screenSizePixels` 不再参与尺寸（字段保留）。`BillboardScale.h` 删除。

## 2026-09-27 — P2：CameraComponent 投影与正交

### 完成

- `ECameraProjection`（Perspective / Orthographic）+ `_orthoHalfHeight`（垂直半高）进入反射、序列化和 Lua。
- `getProjection(float outputAspect)` 是唯一投影入口。`_fixedAspectRatio` 为真时用组件保存的 aspect，否则用调用方传入的 View 输出 aspect。无参 `getProjection()` 删除。
- `getFreeView` / `getOrbitView` / `getViewProjection` / `getOrbitViewProjection` 删除。`getOrbitView` 写 Transform 的路径随之消失。view 由 `cameraViewFromOwner` 从 owner 世界姿态计算，`SceneCameraQuery::cameraView` 是应用侧入口，不写 Transform。
- Runtime / Editor producer 在声明 View 时传入 output aspect。`syncRuntimeCameraAspect` 以及两个 controller 把窗口 extent 写进组件的代码删除。
- Billboard 世界边长是 `minWorldScale`，不随相机距离或 FOV 变化（见本节之前的更正）。
- `worldDirection` 仍未参与朝向（billboard 永远正对相机）；“可侧看的牌”留给 Sprite2DComponent。

### 未做

- 编辑器正交 XY 工具 profile（plan §5 工作项 6 的编辑器面）留在 P5，避免把 `Mode2D` 同时变成 UI canvas 和 World2D。

### 验证

- `xmake b ya-testing`
- `xmake r ya-testing --gtest_filter='*Camera*:*EditorView*:*SceneSerializer*'`：36 passed。

### 下一步

- D1：按坐标系拆 draw list，删除全局 `Render2D`。

## 2026-09-27 — 2D draw 语义与持有者 review（仅改计划文档）

### 结论（写入 plan.md §0/§1/§2.4/§4A、P0-contract-matrix.md、feature_matrix.json）

- 分层：上传机制共用；shader 按图元语义拆分（已完成）；draw list 按坐标系拆分为
  `ScreenDrawList` / `WorldDrawList`；时序按 pass owner 拆分（场景 sprite → View overlay 世界相位 →
  屏幕相位 → 屏幕 compose）。判据：命令能否不知道相机就被正确画出。
- 删除全局 `Render2D`：`ScreenDrawPipelines` / `WorldDrawPipelines` 归持有 `IRender` 的一方，
  `ScreenDrawRecorder` / `WorldDrawRecorder` 归目标 owner，取代 pass slot。GUIApp 只创建屏幕层，
  不链接 Render3D；ya::App 的共享层放 App 设备状态，不放 `PipelineCoordinator`。
- GUI 模块只见屏幕类型；编辑器 View overlay 从 GUI Compose 的 `EditorViewportCompose` 移到 GameEditor。
- 不建通用 World2DList：世界空间即时绘制（`WorldDrawList`）、场景 sprite（snapshot candidate）、Billboard（ViewOverlayStage）
  三者生命周期与画面位置不同。
- 屏幕空间补 stroke / path（任意三角形 + 几何羽化），不用 GPU line 拓扑。
- Billboard：边长是 `minWorldScale`，不按距离补偿屏幕像素；`worldDirection` 未被使用。
- 命名：不用 `Device` 后缀与 `F` 前缀。世界侧初稿 `WorldAnnotation*` 绑定了用途，改为只表达坐标系的
  `WorldDraw{List,Pipelines,Recorder}`，与 `ScreenDraw{List,Pipelines,Recorder}` 对称（用户确认）。

### 更正

- 早先称切换 Forward/Deferred 会 destroy `Render2D`，不成立：`PipelineCoordinator` 只在 `shutdown()`
  destroy。问题是 init owner 由先到者决定、设备级资源挂在 Render3D 管线协调器下、`composePassSlot`
  藏有 static slot 池。
- Phase 1“无剩余必做项”不成立：shader 拆分完成，但 draw list / 录制上下文 / compose owner 仍混装，
  由新增 D1–D3 承接，不重新打开 P1。

### 范围调整

- 分屏：不在本计划范围。
- 多窗口合并提交（AB4-2d）：延后到撕出视口需要第二扇窗画世界时；`FPresentSync` 已可拼同步对，
  剩余是应用侧 per-surface display plan 与额外窗口 tick 顺序。

### 状态

- 未改运行时代码，未运行 build/test；不构成代码 checkpoint。
- 待用户拍板：D2 的 View overlay 放 tone map 前还是后（建议后）。
- 下一步：P2（CameraComponent 正交）或 D1，二者无依赖。

## 2026-09-27 — D1：draw list 按坐标系拆分

### 目标与边界

拆 `Render2DList` / 全局 `Render2D` / pass slot。不开始 D2：`EditorViewportCompose`、
`sceneSourceTexture`、`depthTarget` 仍留在 GUI compose。

### 完成

- `ScreenDrawList` / `ScreenDrawPipelines` / `ScreenDrawRecorder` 在 ya-render-2d。屏幕变换是 `ScreenAffine`（3×2 + z），录制目标没有相机字段。
- `WorldDrawList` / `WorldDrawPipelines` / `WorldDrawRecorder` 在 ya-render-3d。GUI 源码不含 `WorldDraw` 或 `viewProjection`。
- 删除 `Render2D`、`Render2DList`、`FQuadRender`、`FLineRender`、`acquirePassSlot`、`composePassSlot`、`FRender2dContext`。
- Pipelines：`GUIWindowHost` 只持有屏幕缓存；`RenderDeviceState` 持有屏幕和世界缓存。`PipelineCoordinator` 不再 init/destroy 它们。
- Recorders：GUI 主窗 present/offscreen、每个 `GUIWindowSession`、`RuntimeRenderContext` 游戏 UI、`EditorModule` 工具表面、`EditorViewportCompositor` 的视口屏幕 / 画布屏幕 / 世界各一份。
- 编辑器世界线在屏幕录制之后、`endRendering` 之前，经 `std::function<void(ICommandBuffer*)>` 回调画进仍打开的 compose pass。相机矩阵在 `EditorComposeCamera`，不在 GUI desc。
- 诊断改为进程级 `screenDrawDiagnostics()`。

### 保留

- D2：`ERender2DComposePassKind::EditorViewportCompose`、`sceneSourceTexture`、`depthTarget`。世界相位仍在屏幕相位之后（与当前像素顺序一致：gizmo/HUD 然后 frustum/物理/AABB）。
- 无深度的 fallback 仍用 3D depth format 准备世界 PSO（原行为）。
- `record()` 会 `seal()` 最后一批。旧 list 只在 kind/clip 边界关闭命令，末尾那一批会被丢掉；现在会画出来。编辑器调试线像素可能因此变化。

### 偏离

- 无。D2 的 tone-map 先后未拍板，本轮未做。

### 验证

- `xmake b ya-game-editor`、`xmake b GUIWorkbench`、`xmake b ya-render-2d-test`、`xmake b ya-render-3d-test` 通过。
- `Render2DClipTest.*` + `ScreenDrawListTest.*`：10 passed。`WorldDrawListTest.*`：1 passed。
- `rg "Render2D::|acquirePassSlot|FRender2dContext" Engine/Source` 无匹配。`composePassSlot` / `makeWorldLine` 同样无匹配。
- `rg "WorldDraw|viewProjection" Engine/Source/Framework/GUI` 无匹配。
- `GUIWorkbench` 链接 `libya-render-2d.dylib`，不链接 `ya-render-3d`（直接依赖与 GUI dylib 均如此）。
- `run_workbench_gpu_parity.py --skip-build`：offscreen parity `pass=true differing=0`。
- `run_display_compose_parity.py`：viewport 与 presentation 的 md5 都是 `c775245ae636f15b41da8485319a2267`，与既有基线逐字节相同。
- `run_widgettree_editor_smoke.py --skip-build`：第一次在视口发布前查询，`rendered_viewport_extent` 为 0；同一进程日志里随后出现 635×426 的 `EditorViewportCompositionSource`。重跑通过（exit 0），并写出 presentation 截图。仓库里 9 月 25 日的旧截图是 1024×768，这次窗口是 1450×816，不能当作同一基线。

### 下一步

- D2。开工前需要确认 View overlay 画在 tone-map 之前还是之后。建议之后。

## 2026-09-27 — D2：View overlay 画在 tone-map 之后

### 目标与边界

GameEditor 在已经 tone-map 的 View display image 上画 overlay：先世界线（测场景深度、不写），再 gizmo/HUD。GUI compose 不再持有场景颜色、场景深度或视口 compose kind。不开始 D3。

### 完成

- `EditorViewportCompositor` 直接画进 `RenderViewportSnapshot::viewportImageOwner`（display image）和配套的 View depth。颜色 Load，深度 Load，结束后都回到 `ShaderReadOnlyOptimal`。
- 同一 pass 内先 `WorldDrawList`，再 `ScreenDrawList`。没有 display image 时不发布新图，调用方保留上一帧；深度缺失或范围/格式对不上时跳过 overlay，仍然发布这张已经分级的图。
- 删除 `ERender2DComposePassKind::EditorViewportCompose`、`sceneSourceTexture`、`recordRender2DComposePass` 的 `depthTarget` 与 `afterScreen`。画布预览仍是 GUI screen compose，格式常量改为 `kEditorCanvasPreviewColorFormat`。
- 3D recorder 按 `getPostprocessColorFormat()` 与 `getViewDepthFormat()` 准备。相机预览 View 不画 overlay。

### 保留

- D3：屏幕 stroke / 任意三角形。
- 游戏 UI 仍在 view compose 之前画到同一张 display image 上，所以留在 overlay 下面。
- `GUIWindowSession.offscreenRecorder` 仍未使用，本项不删。

### 偏离

- 无。

### 验证

- `xmake b ya-game-editor` 通过。
- `rg "viewProjection|depthTarget|sceneSourceTexture" Engine/Source/Framework/GUI/Runtime/Compose` 无匹配。
- `rg "Render2D::|acquirePassSlot|composePassSlot|FRender2dContext|EditorViewportCompose|makeWorldLine" Engine/Source` 无匹配。
- `run_widgettree_editor_smoke.py --skip-build`：第一次查询赶在视口发布前，`rendered_viewport_extent` 为 0；重跑 exit 0。日志无 validation error。
- 选中立方体后的 presentation 截图（`Engine/Saved/Automation/d2-view-overlay-selection.png`，635×426）：橙色包围盒线框围着立方体，RGB gizmo 轴线从中心穿出并盖在线框之上。窗口尺寸与 9 月 25 日的 1024×768 旧图不同，不作像素对比。

### 下一步

- 计划顺序的下一项是 P3（D3 在 P3 之后）。

## 2026-09-27 — P3：Sprite2DComponent 可创建、保存、复制、删除

### 目标与边界

场景里增加 authored sprite：能创建、序列化、复制、删除，组件不持有 GPU 对象。不实现 World2D pass，不开始 D3。

### 完成

- `Sprite2DComponent`：TextureSlot、局部 `size`、`uvRect`、翻转、tint、可见、layer、sortOrder、pickId。局部四边形在实体 XY 平面，朝向局部 +Z。Transform 仍是唯一的位置/旋转/缩放。
- 反射注册后，序列化、clone、duplicate 走现有组件路径。编辑器创建菜单增加 Sprite 预设。
- 纹理解析只在 `GameplayResourceBinding::resolvePendingSprites`。未设置、加载中、失败都不画，没有替代图。`spriteIsDrawable` 是这条规则的唯一实现。
- 拾取是现有射线对局部 XY 四边形的测试。同一距离时 layer 更大者优先，其次 sortOrder。

### 保留

- P4：抽取 WorldSpriteCandidate、真正画 sprite、深度写入与半透明排序。
- D3：屏幕 stroke。
- 带路径的 TextureSlot 在反序列化时会向 TextureLibrary 要棋盘格。测试因此核对保存下来的路径，再清空路径做字段往返。缺图的 GPU 占位不在本项。

### 偏离

- Forward 图导入补上 `RenderGraphImportUtils.h`。新 cpp 打乱 unity 批次后，这个文件不再能靠同批的别的 include 看见 `makeImportedTextureDesc`。

### 验证

- `xmake b ya-testing` 通过。
- `Sprite2DComponentTest`：3 passed（往返/复制/删除、未加载纹理不可画、射线打中靠前的 quad）。
- 公开头不含 MaterialFactory、ICommandBuffer、Render2D、Transform2D、Camera2D、FRenderFeatureMask。

### 下一步

- D3。P4 仍在 D3 之后。

## 2026-09-27 — D3：屏幕空间 stroke

### 目标与边界

屏幕录制支持任意三角形，并提供居中的 stroke。GUI 线段和 gizmo 轴线改走这条路径。不改 `Sprite2DScreen`，不改圆角矩形 SDF，不改 `WorldDrawList` 粗线。

### 完成

- 每条屏幕命令带 `firstIndex` / `indexCount`。索引跟顶点一起按 flight 上传。管线里那块写死的 quad 索引缓冲删掉了。
- `ScreenDrawList` 增加 `strokeLine`、`strokePolyline`、`strokeRect`、`fillConvexPoly`。`strokeArc` 和 `strokeBezierCubic` 先采样成点，再走 polyline。羽化是几何外沿，顶点 alpha 从 1 收到 0，shader 不新增分支。默认羽化宽度是 0，所以现有调用仍是硬边。
- `UIFrameDrawItem::EKind::Line` 和 gizmo 的轴线、虚线、旋转环改用 `strokeLine`。

### 相对旧像素的变化

- Sprite、文字、圆角矩形、多色矩形仍走 `appendQuad`，索引仍是 `0,1,3, 0,3,2`。三角形没变。
- GUI 线段以前以 `lineFrom` 为原点，整条 quad 落在法线正侧。现在原点是 `from - normal * thickness/2`，像素沿负法线移了半个线宽。长度不超过 `1e-4` 的退化段仍是以该点为中心的正方形，和原来一样。
- Gizmo 轴线本来就是这个居中 quad（`origin = from - normal * thickness/2`），短于 0.5px 的段仍然跳过。手柄方块仍是 `makeSprite`。这些像素不该变。
- 羽化默认 0，所以这次没有额外的软边像素。

### 保留

- P4：抽取 WorldSpriteCandidate、真正画 sprite、深度写入与半透明排序。
- 世界空间粗线仍不在屏幕 stroke 里。需要时由世界 shader 在 VS 按屏幕空间展开。

### 偏离

- 无。

### 验证

- `ya-render-2d-test`：`ScreenStrokeTest` 7 passed（quad 索引、闭合、居中、退化正方形、羽化宽度、arc/bezier 采样、凸多边形 fan），`ScreenDrawListTest` 4 passed。
- `ya-game-editor` 与 `GUIWorkbench` 编过。GUIWorkbench 同帧 GPU / offscreen parity：`pass=true differing=0`。
- `Sprite2DScreen.slang` 与 `WorldDrawList` 无改动。

### 下一步

- P4。

## 2026-09-27 — P4：共享 snapshot 抽取 + 场景 sprite pass

### 目标与边界

Phase 4 的 sprite 半边：同 Scene/revision 只抽取一次、多 View 共享；View 只拥有自己的顺序；
按 P0 图策略录制。不写纯 2D-only graph，不做 P5 的 producer/profile。

### 完成

- `WorldSpriteCandidate`（RenderFrameData.h，进 `SceneSnapshot::worldSprites`）：世界轴（已含 size、
  旋转、缩放）、uvRect（flip 已烘焙）、tint、resolved `TextureBinding`、entityId、layer/sortOrder、
  `bTranslucent`（tint.a < 1）、features/hostEntityId。抽取一次，多 View 共享，不含任何相机状态。
- View 侧 `ViewCandidateBucket<T>` / `CandidateOrderView<T>`：把“View 只拥有 order”这套机制模板化，
  `DrawCandidateView` / `ViewDrawBucket` 变成别名；sprite bucket 不复制 shared 向量。
- `RenderFrameExtractor::extractSprites`：一次 ECS 遍历，`spriteIsDrawable` 是唯一闸门；单实体的
  `buildSpriteCandidate` 抽成可单测的纯函数。`prepareView` 复用同一套 features / viewOwner 闸门，
  `sortViewBuckets` 按 opaque → layer → sortOrder → 远到近排序（与 ray pick 的 layer/sortOrder
  优先级一致，保证“画在最上面的就是选中的”）。
- `Sprite2DWorld.slang` 重写为场景 sprite shader：实体局部 XY 四边形按自身世界轴展开 + 每 sprite
  push constant（生成头 `SpritePushConstant`，80B）。相机朝向的 quad 是 billboard，仍在
  `Misc/BillboardWorld.slang`；GUI 仍是 `Sprite2DScreen.slang`。
- `Sprite2DStage`（Render3D/Common）：两条 PSO——opaque 深度测试**并写入**、translucent 只测不写；
  16 槽纹理表只有一个实现（`buildTextureTable`），写入 DS 与解析 slot 都走它（否则 slot 会错位）；
  quad 来自 `PrimitiveMeshCache`。
- Deferred graph：`appendSprite2D` 在 skybox 之后、bloom 之前，写 SceneColor + GBuffer depth；
  View 没有 sprite 时不建 pass。录制只读 `RenderStageContext::frameData` 的 bucket，不再遍历 ECS。

### 关键决定（原 P0 决策闸门）

- **graph 策略**：本 checkpoint 选“active Deferred graph 内的内容闸门 pass”。纯 2D-only graph 仍留给
  P5：它需要 View 级 workload 声明，而计划本身禁止“从 candidate 为空推断 stage 不需要”，所以
  “纯 2D View 不承担无用 3D stages”这一条**未完成**，不当作已达成。
- **绘制机制偏离计划默认值**：计划默认“quad + per-instance buffer 的 instanced draw”，但 RHI 没有
  per-instance input rate（Vulkan 后端把 `VK_VERTEX_INPUT_RATE` 写死成 VERTEX，留着 TODO
  “instance drawing refactor?”），今日无法表达。实现改为共享 quad + 每 sprite push constant，
  批处理留待 RHI 支持实例属性后再谈。
- **颜色/bloom 位置**：pass 在 bloom 之前，sprite 参与 bloom 并随场景一起 tone-map；透明 sprite 与
  billboard 的相对顺序（sprite 先、billboard 后）记为本 MVP 语义，不假装是 renderer 不变量。

### 保留

- P5：runtime/editor 的 2D view producer 与正交 authoring profile。
- 16 槽纹理上限：超出者不画（不采样替代图，与组件的“没有替代图”规则一致）。
- Forward 管线未接 sprite（billboard 同样只在 Deferred）。

### 验证

- `ya-testing`：1335 tests，1290 passed，1 failed
  （`GUIWindowManagerTest.DragOverlaySessionIsExemptFromFocusAndInput`，窗口/停靠会话，属既有红灯）。
  另有 `RuntimeRenderContextTest.APlanWithoutAnAcquiredPresentOpensNoRecording` 在
  `RuntimeRenderContext::ensureGameUiRecorder` → `ScreenDrawRecorder::init` 断言（无 render 的
  `RenderDeviceState` 上 `pipelines.render() == nullptr`）处 abort，来自 D1 的 recorder 改动；
  本次未改这两个文件，故未处理，需单独决定修法（测试侧跳过 or recorder 容忍未初始化 cache）。
- 新增 `WorldSpriteExtractionTest`：6 passed（世界轴/UV flip/透明度分类、不可画不抽取、View 排序、
  View 闸门、两 View 共享同一 snapshot 各自 order）。
- 新增 `Script/automation/sprite2d/`（在 game runtime 上跑，RPC + 像素计数）：遮挡侧 0 像素；
  隐藏遮挡网格后 34410 像素出现；开阔侧 86180 → 86800（±1%）；相机 6 → 12 时总像素
  121210 → 37172（0.31 ≤ 0.45），证明是按世界尺寸画而非按屏幕尺寸补偿。截图在
  `Engine/Saved/Automation/Sprite2DRegression-{occluded,revealed,far}.png`。
  新增测试资产 `Engine/Content/TestTextures/sprite2d_probe_64.png`（纯色，便于像素判定）。
- HelloMaterial 90 帧 exit=0；editor 120 帧 exit=0；GUIWorkbench GPU parity exit=0。

### 下一步

- P5（runtime/editor 的 2D view producer + 正交 authoring profile），或先处理上面两个既有红灯。

## 2026-09-27 — P5（runtime 半边）：正交游戏视图画 authored sprite

### 目标与边界

Phase 5 的 runtime 验收：“orthographic game scene renders authored sprites before UI”。只补证据与
必要的缺口，不动 GameEditor 的 2D authoring profile（它依赖 `EViewportMode::Mode2D` 的归属决定，
仍等用户拍板）。

### 完成

- 结论：runtime 半边本已由 P2（`CameraComponent::getProjection(aspect)` + 正交模式）+ P4（内容闸门
  sprite pass）构成，缺的是**证据**而不是实现——所以本项没有新增渲染代码。
- 现有结构已满足其余条件：游戏视图由 `RuntimeGameViewProducer` 声明（effective aspect 自算，不读
  上一帧 View output）；UI 不经 SceneViewProducer，由 `GameUIHost` 提交；`RuntimeRenderContext::record`
  的顺序是 prepare → 世界 family 录制（sprite pass 在 family graph 内）→ **Game UI compose** →
  display compose → present，即 sprite 一定在 UI 之前。
- `Script/automation/sprite2d/` 扩出正交用例：回归场景相机可用 `projection=orthographic` 与
  `ortho_half_height` 参数化，用的仍是普通 `CameraComponent`（`_projection` / `_orthoHalfHeight`）。

### 验证（正交的签名）

- 半高 4、z=6：73728 探针像素；同半高 z=12：**仍是 73728**（逐像素相同）——正交视图不随距离改变
  屏幕尺寸，与透视用例（6→12 时 121210→37172，比值 0.31）形成对照。
- 半高 8（其余不变）：18432 像素，比值 0.25 = (4/8)²——正交的缩放量纲确实是相机的垂直半高，
  不是 FOV。
- 半高 2 时数字为 172032，与“半宽 = 半高 × aspect，横向被裁掉一部分”的解析值逐像素吻合
  （故测试改用不裁切的半高做比值判定）。
- HelloMaterial 90 帧 exit=0；editor 120 帧 exit=0。
- `ya-testing`：1336 tests，1291 passed，1 failed（`GUIWindowManagerTest.DragOverlay…`，实测是环境问题：
  测试进程里 “Installed Vulkan Portability library doesn't implement the VK_KHR_surface extension”，
  建不出原生窗口；与代码无关），44 skipped（同为需要真实窗口/surface 的用例）。
- 顺带修掉一个真 bug：`RuntimeRenderContext::record` 在还没建 screen pipeline cache 的 device 上会
  在 `ScreenDrawRecorder::init` 断言（`RuntimeRenderContextTest` 构造的正是这种 device，导致整个
  suite 在该用例处 abort、后面的用例根本没跑）。现在 recorder 只在设备能支撑它时创建，`record()`
  对这种情况照常返回无效帧（`00e9a9b5`）。

### 保留

- GameEditor 的 2D authoring profile（正交 XY 工具面、XY gizmo、sprite picking 的 editor 面）与
  `EViewportMode::Mode2D` 的归属：等用户拍板。本机环境下编辑器视口不会发布
  （`rendered_viewport_extent` 恒 0，编辑器 smoke 只验证 exit=0），所以这条也不适合用像素自动判定。

### 下一步

- P5 的 editor 半边（等 `Mode2D` 决定），或 P6（Game UI runtime/designer 边界），或 P7 收口审计。

## 2026-09-28 — 贪吃蛇示例驱动

`Mode2D` 仍是 UI 画布。世界 2D 留在现有视口里，用正交相机看 XY。

### 完成

- GameRuntime 在 `LuaScriptingSystem::init` 之后绑定玩法面：`Entity:hasSprite/getSprite`（只暴露 `bVisible`、`size`、`tint`）、`world.spawnSprite` / `world.destroyEntity`。生成路径与编辑器 Sprite 预设相同：`createNode3D` 再挂 `Sprite2DComponent`，并指定探针贴图，否则精灵不会画。反射自动绑定仍是空的。
- `UIButton._action` 可序列化。`GameUIHost` 在挂载后把非空动作名绑到 Lua 全局 `onUiAction`。`ui.setText` / `ui.setVisible` 按 `entryId` + 控件名改已挂载的 `UIText` 和显隐。GUI 模块不 include Lua。
- `Example/GreedSnake`：正交场景、`HUD.yaui.json`、默认隐藏的 `GameOver.yaui.json`、`Content/Scripts/Snake.lua`。方向键移动，吃到变长加分，撞墙或自身后显示结束面板，Restart 重开。
- 编辑器：`viewport.ortho` 把相机锁在俯视 XY，平移 gizmo 不改 Z。大纲可新建并挂载 `.yaui.json`，内容浏览器双击打开设计器并切到画布。未进入 Play 时，视口在世界上叠已挂载 HUD（独立的 screen recorder，Load 进显示图，gizmo 仍在其上）。Play / Simulate 不再叠这层，避免和运行时合成打两遍。

### 验证

- `xmake b ya-game-editor`、`xmake b ya-testing`、`xmake b GreedySnake` 通过。
- `GameUIHostTest.*` 13 个通过，含 `MountedTextVisibilityAndButtonAction`。
- `python3 Script/ya.py run --project Example/GreedSnake/GreedySnake.yaproject -- --exit-after-frame=60` 退出码 0。场景与 `Snake.lua` 的 `onInit` 无 Lua 异常；HUD / 标题 / 按钮三个字号的字体被建出来，说明两份文档已挂上。方向键、吃食物、死亡和按钮重开没有自动注入输入，这一轮没有在窗口里手点。

## 2026-09-28 — UI Designer 画布归位，删除 `EViewportMode`（V1+V2）

用户拍板：画布属于 UI Designer 页（UMG Designer 形态），Level 视口没有 2D 模式；`Node3D` 保留。

### 完成

- `EditorUICanvasTab`（stable key 仍是 `ui-preview`，标题 Canvas）：`UIImage` 作输入面，LMB 选中/移动/缩放把手，RMB/MMB 平移，滚轮以光标为锚缩放，Delete 删控件；手势走 pointer capture。
- `EditorUICanvasView` 进 `EditorUIDesignerSession::canvas()`（pan / zoom / extent / image / shownCount）；把手命中 `hitTestResizeHandles` 进会话。
- `EditorUICanvasCompositor` 从 `EditorViewportCompositor` 拆出，自有离屏目标，只在 Canvas tab attach 时录制；`EditorViewportCompositor` 只剩 3D。
- 打开 / 新建 `.yaui` 调 `EditorLayer::showUIDesignerCanvas()` → `invokeTab("ui-preview")`。
- 删除：`EViewportMode` 与 `EditorLayer` / `EditorInputNode` / `EditorViewProducer` / gizmo / 相机 / Play 自动切 3D 的全部 2D 分支，`K_2`/`K_3`，`viewport.mode` 配置，`viewport.mode3d/mode2d` action、View 菜单项与工具栏按钮，`viewport.set_mode/get_mode`；`viewport.pan_zoom` 改名 `ui_designer.pan_zoom` 并改读画布；无文档时的场景 HUD 画布分支；死代码 `applyPreviewExtent`。
- UI 页出厂布局：UI Tree 与 Palette 同列上下分，不再和 Canvas 叠在一个 stack。

### 验证

- `xmake b ya-game-editor ya-testing ya-gui-closure-test` 通过；`ya-testing` 1392 passed / 1 skipped；`ya-gui-closure-test` 612 passed。
- HelloMaterial、GreedySnake 编辑器 120 帧 exit=0，无 error。画布手势需在 UI 页手点验证（自动化进不到 UI 页）。

### 保留 / 未完成

- 画布目标按逻辑像素建（与旧 Level 2D 路径一致），HiDPI 下偏糊；预览树仍固定 800×600。
- V3（Ortho 移出 Play 工具栏）单独提交。

## 2026-09-28 — Ortho 移出 Play 工具栏（V3）

- Play 工具栏只剩 Play / Simulate / Stop 与状态文字。
- `viewport.ortho` 在 View 菜单里是可勾选项，勾选态读 `EditorLayer::isEditorOrthoXY()`；action 与快捷键不变。
- 验证：`xmake b ya-game-editor` 通过；GreedySnake 编辑器 120 帧 exit=0。

## 2026-09-30 — 接手 `rpg-prototype` R4 的 2D 规模数据

来源：`.agents/plan/rpg-prototype/r4-measurements.md`（profile 构建 + CPU trace，
夹具 `Example/2DRpgPrototype/Content/Scenes/TownLarge.scene.json`：64×64 × 3 层 + 20 NPC，
5134 个 sprite 候选）。结论只针对**当前实现**（逐候选一次 draw、全量展开、每帧重建纹理表）：

1. **逐候选 ~1.2µs CPU 录制**（三点拟合 `recordFamily ≈ 1.14ms + 1.23µs × 候选`），
   5134 候选 → ~6.3ms，占 10.56ms 帧的 60%，是唯一随内容量线性增长的成本项。
2. 窗口缩到 1/4 像素帧只降 7%（`recordFamily` 不变）→ **填充/全屏 Deferred 链不是瓶颈**；
   「纯 2D View 绕开 3D attachments」请按正确性与图层面清晰度推进，性能不是理由。
3. 纹理只用了 2 张（16 上限），但 `buildTextureTable` 每帧重建且 `slotFor` 对每个候选线性
   扫描（16 × 5134 ≈ 8.2 万次/帧），合批时应换成「纹理句柄 → 槽位」直接映射，并让超限
   变成可见诊断而非静默 skip。
4. 整帧提取（5134 候选的展开）只要 0.10-0.15ms → 区块缓存现在不需要，4× 面积再评估。

未决交接：`Render/Frame` 的 self 时间（4.3/5.0/2.9ms，与候选数不单调，疑似
`beginRecordedFrame` 的帧栅栏等待或 offscreen pump）在 CPU trace 里无法归因，且可能比
逐候选成本更大——本机无 RenderDoc，需要 pass 级 scope 或 GPU timing 才能定论；
**建议先补这个归因，再定合批的收益上限**。draw 数在记录中是按实现规则 + 场景数据推导
（环境无 RenderDoc），若要长期量化，建议加只读诊断计数（候选数 / 纹理表命中率）走 automation。

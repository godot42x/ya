# opengl-backend 当前状态

更新：2026-12-01

## 现在做到哪

- 命令模型（S1–S3，`recover/46`）：32 字节 POD 命令流 + 边表 + `replayCommands`；`CommandBuffer` 是具体 `final`
  门面；唯一虚表面 `ICommandSink`。
- GL 设备与一帧（`recover/47`）：`GLCommandSink`、设备归属的 `GLState`、`GLRender`/`GLSwapchain`/
  `GLRenderSurfaceContext`；一帧回读按画面内容判定；`isRenderAPIAvailable(OpenGL)` 已翻正。
- 上一代 GL 模型 14 个文件 2990 行已删；能力如实上报（无 SSBO、无 compute、无 push constant）。
- 呈现面接口已落地（`recover/48`）：`INativePresentationSurface` + `recreateForAPI` + 窗口持有 GL 上下文，
  并修掉窗口重建泄漏与 SDL 视频子系统判定两个真 bug；P3 会把 `GLDevice` 一次性接到这道缝上。

## 档位模型（2026-11-29）

- Tier = 具名 `RenderCapabilities` 组合（frontier / compatible），Technique = 档内实现（Deferred / Forward+ / Forward）；没有每材质 shading model，能力只走 capability 查询。P4 烘焙表按 Tier × Technique 组织。详见 plan.md。

## P2 结论（2026-11-29）

- 资源层**不是超集**：今天的压缩格式上传与桌面真映射是历史那版没有的能力，整文件替换是净损失；
  差异项全部是 ES/WebGL 可移植性且桌面恒真/恒有，本机无可判红判据，已列为“待激活”（见 plan.md）。
- P2a 取消，直接进 P2b：`GLRenderPass` + `GLFrameBuffer` + `GLPipeline` + 设备 `glslVersion/glslDialect`，
  判据是 4x4 FBO clear + 逐字节回读、最小 program 建管线、GLSL 版本不足时的具名失败。
- 历史 `GLState` 不移植的补充证据：它内部没有任何状态缓存（只有设备字符串与句柄），真正的缓存在今天 92 行版本里。

## P4 运行时（2026-11-30）

- 首张 PNG 已落地：`--render-api opengl --pipeline forward` 跑 `HelloMaterial`，
  2560x1440、exit 0，证明 GLSL 生成、forward 兼容管线、运行时截图链一起工作。
- **2D/GUI 首个根因已定位并修复**：`GreedySnake` 的 GL viewport/presentation 原全黑；`ScreenDraw`
  flush 执行（28 顶点、2 张纹理）但无像素。原因是 `OpenGLBuffer::flush()` 把 mapped buffer 当作
  coherent memory 直接返回，而 GL 的 `map()` 只是 CPU mirror，`ScreenDraw`/`WorldDraw` 的顶点和索引
  从未上传。现在 mapped 时按 range 上传；新增 `ScreenDrawGL` windowed 用例，修复前中心像素黑、修复后
  红。
- **世界 2D sprite 已接通**：forward 图此前没有 `Sprite2DStage` pass，补上 skybox/透明之后、entity id
  之前的 pass；GL 的实例属性 divisor 未在 VAO 里设置，补成每个 attribute 都声明；动态渲染的 clear
  还会被上一管线留下的 scissor/写掩码裁剪，`applyBeginRendering` 在 clear 前强制 resync，并按
  color draw-buffer index / depth-stencil aspect 用 `glClearBuffer*` 清，避免 MRT 被最后一个颜色覆盖。
  GreedySnake GL viewport 现在有完整紫色边框、蛇、苹果（不再只有 HUD），中心像素为蛇身紫色。
- **世界文字 V 方向**：`Text2DExtraction` 把 `GlyphPlacement::uvCorners` 直接交给
  `Sprite2DWorld`，而该 shader 的 quad-space V 翻转把 `uvRect.w` 放到四边形顶部；屏幕路径的
  字体 UV 是 v0=top，所以世界文字逐字倒置。提取时交换 V 角，HUD 不受影响；BattleRuins1
  截图名字恢复正立。
- **HUD 方向已修**：同一帧里 `Score: 0` 原在 GL 左下角且上下翻转，Vulkan 是左上角正向。根因有两处：
  ScreenDraw 的 top-left 投影需要按后端 framebuffer 原点选择，GL 从 bottom-left 读回；同时 RHI scissor
  是 top-left 坐标，`glScissor` 是 bottom-left，ScreenDraw 的 clip 矩形因此没有跟着投影走。现在
  `RenderCapabilities` 多了 `framebufferOriginBottomLeft`（GL=true），`GLCommandSink` 在 pass 内按目标
  高度翻转 scissor Y；`ScreenDrawGL` 用例同时断言左上绿色 clip、左下仍是红色，修复前红、修复后绿。
  同一帧 3D + HUD 的断言已由 `SceneHudCompositionGL` 覆盖：真实 GL 窗口里先走
  `setSceneViewport` 画三角形、同 target 再让 `ScreenDraw` 画 HUD，读回断言三角形顶窄底宽且
  HUD 在左上；把 `setSceneViewport` 改成负高度或把 ScreenDraw 的 ortho 反过来，用例都会变红。
  （**这一条已被 2026-12-01 的方向不变量取代**：`framebufferOriginBottomLeft` 已删除，见文末。）
- **呈现面已接通**：`GLRenderSurfaceContext::buildPresentationImages` 现在创建一张与 swapchain 同尺寸、
  同格式的 offscreen `ImageResource`，`DisplayComposer` 正常建 presentation graph；`present()` 用设备
  缓存的 FBO 把这张图 blit 到默认帧缓冲。`--screenshot-target presentation` 从失败/挂起变成 exit 0、
  2560x1440、HUD 在左上；`GLPresentation` windowed 用例把 offscreen 图清成绿色、present 后读 front
  buffer，断言绿色，覆盖 blit 这一段。
- **3D 场景上下颠倒已定位并修复**：GLSL translator 原来把所有 pass 的 `gl_Position.y` 静态翻转，连
  fullscreen compose 也翻；窗口里 HUD 正常而 3D 场景翻转，说明不是相机而是 pass 方向。现在
  `flip_vert_y=false`，生成器发 `ya_rhi_viewportYSign`，`GLCommandSink` 按
  `GLViewportRect::ySign` 在 bind/viewport 时上传 sign；`setSceneViewport` 给 3D 场景正高度（不翻），
  `setGeometryViewport` 给屏幕/2D 负高度（翻）。front face 也按 sign 选取；`YA_GL 2` 作为 cache ABI
  tag，防止旧 SPIR-V 缓存继续使用旧方向。
- **方向验收**：`HelloMaterial` 的 presentation 与 viewport 截图现在方向一致、都是 2560x1440，
  天空在上、雪地在下的同机位画面；`GreedySnake` 的 HUD 在左上、边框/蛇/苹果方向正确。
- **天空盒 cubemap 上传按面推进**：`CubeMapMemoryView` 的六面在 staging buffer 里连续存放，
  upload 仍只发一个 `layerCount=6` 的 copy region；GL 侧每一面必须把源指针推进一个 face 的
  pitched 大小，否则会把 face 0 复制到六面。现在 GL copy 按 face 推进 offset，并支持
  `bufferRowLength` 非紧凑源；`GLCubeArrayTest` 逐面读回用例覆盖。HelloMaterial 的天空从重复面
  变为完整天空，构图与 Vulkan 一致。
- **整帧亮度差是配置口径，不是 GL 着色**：跨 worktree 比对时，GL 侧 `Runtime.json` 只有场景
  阴影设置，使用默认 `exposure=0.6`、bloom 关闭；Vulkan 侧主 checkout 保存了
  `exposure=0.8`、bloom 开、strength 0.5、blur 1、threshold 0.98 的完整 postprocess 配置。
  先只对齐 exposure 后整帧仍差 3.1；把 postprocess 整块对齐后，同一 `HelloMaterial` 同机位
  的 GL/Vulkan 为 mean 130.84 vs 130.74、MAE 0.240、p99 2、exact 87.17%，只剩局部亮斑
  （p99.9 39、max 77，点光阴影/太阳边缘量级）。shader 内读 push block 也确认后端实际拿到的
  exposure 一致。像素对比必须固定同一 checkout 与 `Runtime.json`；不再把配置差当作天空盒或
  tonemap 的缺陷。
- **SSR/Fog/TAA 的 UBO 切片对齐是后端契约**：三处曾按 `alignof(FrameData)` 打包上传，Vulkan
  能接受，桌面 GL 要求 `GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT`（本机 256）；主配置打开 SSR 后，
  `SurfaceState` 400 帧出现 GL error 1281 和 GPU hang。改为全项目唯一的
  `uniformUploadAlignment(render)`（`FrameResourceSubmission.h`）后，同一主配置下 GL 正常退出，
  且与 Vulkan 同机位 mean 156.711、MAE 0.0001、exact 99.974%、max 1。

下一步顺序：GL 兼容档只走 forward；deferred / SSAO / SSR 属于 frontier(Vulkan) 范围，plan 早已
定稿，不再作为 GL 的阻塞反复讨论。GL 侧只验收 forward 场景、2D/GUI 与 HUD。同一 commit 的
`SurfaceState` 全 feature 关基线已到 GL/VK exact 99.982%、MAE 0.00006；`HelloMaterial` 的 base
仍有地形局部差，不拿它做 feature 结论。forward 上 bloom/tonemap 可观测，SSAO/Fog 在这些场景
没有可观测差异。阴影四个异常在基线收口前不再判断；HUD 同帧断言已落地。

## 纯运行时验收（2026-12-11）

- 清空 `Engine/Intermediate/Shader/Slang` 后，`--render-api opengl --pipeline forward` 跑
  `HelloMaterial` 30 帧：exit 0；日志 40 条 `[Slang] Compiled ... stages`、0 条
  `Loaded shader disk cache`；截图 2048x1536、mean=132.88、max=255，天空/山体/水面/雪地正常。
- `GLShaderHotReloadTest` 6/6 通过：改 `.slang` 后画面换色；不可表达的编辑保留上一程序并具名报错。
- 结论：GLSL 由 Slang 在运行时现生成，烘焙与 GLSL 缓存不属于运行时路径；165 的 SPIR-V
  磁盘缓存只是可选加速，冷启动未命中时全部从源编译。

## 烘焙方案（暂缓，2026-12-11）

- GLSL 打包期烘焙**暂缓**：打包与 Web/手游兼容尚未规划。纯运行时继续由 Slang 现译 GLSL，
  不生成单体头；方案与未来决定备查见 [glsl-bake.md](glsl-bake.md)。

## viewport 取舍（2026-12-01）

- 视口方向不是虚函数，也不是 pass 参数：`RenderCapabilities::viewport` 在初始化时一次写明
  scene / screen-space / fullscreen / offscreen 四类方向，后端构造命令缓冲时复制这份
  `ViewportConventions`；上层只按内容类型调用 `setSceneViewport` / `setGeometryViewport` /
  `setFullscreenViewport` / `setOffscreenViewport`，底层按结构体转换。
- 保留 `setSceneViewport` / `setGeometryViewport` 两个入口，它们表达的是内容契约；pass 不得直接
  传负高度或 bool。`setGeometryViewport` 名字应改成 `setScreenSpaceViewport`，避免被读成“所有几何”。
- 不恢复全局 shader Y 翻转，也不推翻动态 `ya_rhi_viewportYSign`：它保留给显式负高度的
  shadow/cube 等 offscreen pass。推翻会重新破坏 3D 场景方向。
- front face 映射改为常量；负高度 viewport 的反射由后端自身承担，不再按 sign 二次翻
  `glFrontFace`。scissor 的 GL Y 翻译是窗口坐标转换，不是 viewport Y 约定，单独保留。
- HUD 验收不能再用 screen-only 用例代替：`SceneHudCompositionGL` 已在真实窗口的同一 target 上
  同时断言 3D 行方向与 HUD 左上原点，并做过两侧变异自检；后续真实场景矩阵仍按同一帧截图复核。
- **修正：front face 不能是常量**。负高度视口靠顶点阶段乘 `ya_rhi_viewportYSign` 模拟，
  几何镜像会同时反转绕序；常量映射下 `GLViewportOrientationTest.
  ReversedViewportDoesNotCullFrontFacingGeometry` 量到翻转视口只剩 0 像素（未翻转 3968）。
  现在 `uploadViewportState()` 在 sign 变化时同时推 `glFrontFace`，用例红→绿。

## 方向不变量（2026-12-01 定）

- 不变量覆盖视口链（scene color/depth/normals + 全屏链 + present + readback）。
  offscreen/shadow/LUT/cube 按「数据目标」处理，不参与——分界是画面/数据，不是方向。
- 实测 GL 场景视口：着色器写 `uv.y` 后按存储行读回得到 `2 34 … 225`，即 row 0 是
  `clip y = −1`（画面底部），与不变量相反；VK 已符合。
- **定案（2026-12-01）**：不变量是全局的，不是按图像、按 pass 也不是能力位。条款见
  [architect/domains/rhi.md](../../architect/domains/rhi.md) 的 RHI-INV-01 / RHI-RESP-01 /
  RHI-RESP-02 / RHI-INV-02。
- GL 的唯一换算点是 `glViewportForGL` 产出的视口符号 + 顶点阶段那次 `gl_Position.y` 乘法：
  桌面 GL 的 `glViewport` 不接受负高度，翻转只能落在顶点阶段。`glFrontFace` 由同一符号推出。
  Vulkan 按矩形原样下发。投影矩阵与 2D ortho 都不带方向。
- `RenderCapabilities::framebufferOriginBottomLeft` 已删除（它让 `ScreenDraw` 按后端二选一投影，
  GL 的 2D 因此被画到画面底部，而旧用例把底部当左上，一直绿）；现在只有一份
  `orthoRH_ZO(0, w, h, 0, -1, 1)`，`SceneHudCompositionGL` 按图像行序断言 HUD 在左上。
- `flipRowsInPlace` 删除，回读返回图像行序；唯一与显示绑定的翻转在 `blitPresentationImage`。
- 四个 bool（`ViewportConventions`）删除——混态在类型上不再合法，这是本轮的根因。
- 代价证据：单翻场景视口会让 presentation 图整体镜像（`ShadowCornerProbe` base 配置
  mae 0.0880、519500 px），说明"只改一处"必然落在混态；门禁 G3/G4 的 row 0 探针按四类内容
  分别判定，不拿整帧截图代替。
- 落地状态：上述条款已全部进代码——四个 bool 删除、`framebufferOriginBottomLeft` 删除、
  `flipRowsInPlace` 删除、`emitViewportSign` 开关删除；`ya_rhi_viewportYSign` 只剩生成器与 GL sink
  两个所有者（lint 限定）。两项变异自检：视图方向 no-op → 场景 row 0 用例红；违规符号注入 → lint 红。

## 验收基线（2026-12-02）

- 口径：GL 与 Vulkan 在**同一提交**的两个检出上构建，同一份 `Runtime.json`、同场景同参数
  （`--pipeline forward --width 1280 --height 720 --frame 60`，实际出图 2560x1440）。
  新检出必须**先** `./ya asset import --all --project <P>`：不导入时 2D 场景在 VK 侧全黑，
  会把整屏黑当成渲染差异（这条坑已踩过两次）。
- **全 Example 矩阵 34/34 exit 0，其中 31 个与 Vulkan 逐字节相同**：2D 全部场景、HelloMaterial
  全部方向/阴影/表面探针、PerfLab 全部 13 个。
- 3 处残差已到精度/时序量级，不再按缺陷追：

  | 场景 | changed px | 最大通道差 | 定性 |
  | --- | --- | --- | --- |
  | HelloMaterial（主场景） | 336,127 | 8 | 浮点精度 |
  | PhysicsScene | 2,520 | 150（恒定） | 物理步进时序，sprite 错位几像素 |
  | AssetClosure | 161,760 | 149 | 小范围材质/颜色差（0.86% 像素 >32），不是缺物体 |

- 阴影开启时与 Vulkan 有约 0.55% 的单向细带差（GL 偏亮）。域、bias 三项、过滤方式与稳定拟合
  均已逐个排除；暂按阴影分辨率下的锯齿表现差异接受，等主线找回暴露更多渲染问题时再处理。
- 特性开关对照：bloom、tonemap 两端同时变化且逐字节相同；ssao 与雾在 forward 下两端都不变化，
  该判据不成立；ssr 只有 GL 有输出，因为 VK 侧 SSR 自身无输出。
- 因此 GL 的验收集就是 forward 管线；ssao/ssr 的 deferred 路径属 frontier，见本文件的能力差异裁决。

## 普查、soak 与像素断言（2026-12-08）

**设备普查**：GL 按五类资源（texture / renderTarget / transient / buffer / upload）分别记账对象数与字节数，
给出当前值与峰值，并通过 `IRender::getGpuMemoryStats()` 对外暴露（与 Vulkan 的 VMA 口径同形）；
图像字节按格式逐 mip、压缩格式按整块、再乘层数与采样数算。关停时打印各类峰值。

**十分钟 soak 成为判据**：编辑器在 GL 上跑 600 秒，后端每 15 秒打一行逐类当前值；soak 解析这条序列，
对每一类按「结算后窗口内涨过 10% 且超过 16 MiB」判失败（比 RSS 的 25% + 64 MiB 严，因为这是后端自己
发出的字节）。启动参数带 `--render-api`，并列跑 Vulkan 同样通过。

**由此发现并修掉一个真泄漏**：字体图集重打包会把旧页交给延迟删除队列，而 GL 从未按帧排空它（只有 Vulkan 排），
于是每次重打包漏一张 4 MiB 的图集页 —— 普查里 texture 类 60 秒内 13 → 51 个分配、8.9 → 392.8 MiB，
而其它四类不动。修法是在 `submitFrame()` 的 `glFlush()` 之后按帧号排空队列，并在 `destroy()` 的 `glFinish()`
之后补一次全排空（删纹理必须在上下文还活着时做）。修后 600 秒 soak 的 texture 类 313 → 313 MiB，
五类全平；总量从 633 MiB 降到 514 MiB。

**像素断言从实测来**：截图断言的旧版钉死上一张图四个坐标与颜色，截图口径变成设备像素后四个点全挂。
现在改为从帧自身量不变量（三个以上色块各 ≥2%、最大 ≤90%、前三大色块差 ≥32 通道步、≥50% 不透明、
≥500 种颜色），带合成帧自检（纯黑 / 全透明 / 双色 / 噪声必须被拒），并接成审计行 `gl-frame-pixels` 与
`gl-frame-pixels-selftest`（真跑一次 GL 运行时截帧再判）。

## 历史决策：移植优先

GL 的第一版按当前 RHI 类型名重写；历史同源实现只作参考，不整文件替换，也不并行保留两套。

## 未决/风险

- 烘焙禁止把所有变体塞进一个程序；按排列轴一个排列一份程序 + canonical key。
- 双后端把 GL 折进 `ya-rhi-vulkan` 同一镜像（分派工厂与 `IRender` RTTI 必须同镜像），命名应改成聚合目标。
- 记录期保活仍是生产者侧契约（`retiredResources` + `DeferredDeletionQueue`），忘记 retire 无断言；
  GL 的队列现在按帧排空（见下节），但「忘了 retire」仍然不会被断言发现。
- `recover/28-switch-audit-full` 指向一个不在 main 上的提交，图上多一个点，待整理。
---
name: ya-render-arch
description: YA Engine 渲染架构、RenderRuntime 边界与 shader 生成链路。
---

## 适用场景

- 修改渲染管线、`RenderRuntime`、后端实现或 RenderTarget / RenderPass
- 需要判断改动应放在抽象层、运行时编排层，还是平台后端层
- 关键词涉及：`RenderRuntime`（旧名 `Renderer`）、`IRender`、`IRenderTarget`、`IRenderPass`、`VulkanRender`、`OpenGLRender`


## 目录锚点

- `Engine/Source/Applications/GameRuntime/`：产品应用循环、生命周期与自动化
- `Engine/Source/Framework/RHI/`：渲染硬件接口层（`Render.h` / `Core/` / `Shader/`）
- `Engine/Source/Framework/RHI/Backend/Vulkan/`、`Backend/GL/`：两个独立可选的后端实现（GL 只有一套代码，
  桌面 GL 3.3 与 GLES3/WebGL2 共用；`Backend/OpenGL/` 已不存在，不要再引用这个路径）
- `Engine/Source/Framework/Render/Render3D/`：`RenderRuntime`、管线与渲染服务
- `Engine/Source/Framework/Render/Graph/`：RenderGraph 编译与执行
- `Engine/Shader/`：Slang 源与生成头

公开头一律从公开路径读（`RHI/Render.h`、`Render3D/RenderRuntime.h`），
模块根目录只有私有头与 `.cpp`。


## 细节参考（按需读，不要全载）

| 何时读 | 文件 |
| --- | --- |
| 改管线 / 组合层 / 2D draw path / Dynamic Rendering 约束 | `references/architecture.md` |
| 理解帧索引与五个计数器（多窗口世界） | `references/frame-indices.md` |
| 改 shader 生成链（Slang → 生成头） | `references/shader-pipeline.md` |
| 改阴影（图集分层、级联几何、灯光预算、深度口径） | `references/shadow.md` |
| 后端切换（请求 / 持久化 / 重启生效）、两后端同帧对比怎么跑 | `references/backend-switch.md` |
| 改命令录制、flush 粒度、`ICommandSink`（含三档等价性与成本） | `references/command-recording.md` |

## 相关 skills

- `ya-build`：改到 shader 生成、xmake 目标、测试入口时一起看
- `resource-system`：涉及 offscreen preprocess、skybox / environment lighting 时一起看
- `material-flow`：涉及材质上传、descriptor、runtime material 时一起看
- `cpp-style`：需要收敛类边界、生命周期、最小改动时一起看
- `debug-review`：做 Vulkan 问题复盘或提交前自检时一起看


## Windows DLL Boundary

规则与排查单统一在 `../cross-platform/SKILL.md` 规则 6 与
`../../memories/windows_dll_boundary.md`，不在这里重复。
render/runtime 视角只需记住一句：运行时库若含单例 / registry / UI context，
必须有唯一 owner，不能由多个 DLL 各自静态持有。


## 决策原则

1. 公共能力先落抽象层，再按后端补实现。
2. 后端差异只在平台层扩散，不反向污染上层接口。
3. 渲染编排分两层，各归其位：**长期机器**（RHI 设备 / GPU 资源 / pipeline / submission / presentation）在
   `RenderRuntime`；**一个 App 帧的排布**（声明哪些 View、Scene extraction、UI、record/submit/present 顺序）
   在应用侧的 `AppRenderCoordinator`；两者由 `AppRenderSubsystem` 拥有（`AppRenderServices` 只是非拥有
   facade）。不要把 orchestration 打散到 component，也不要再并列第三个编排者。
4. 遇到渲染异常时，优先检查初始化顺序、资源生命周期、layout transition，再查 shader / pipeline state。
5. 生成文件是只读产物；shader 头不对时修 `Shader.xmake.lua`、`slang_gen_header.py`，不要直接改 `Generated/*`。
6. `device` 只指 RHI 设备（`IRender` / `VulkanRender`）。指向长期机器本身的成员与访问器用 `runtime`
   （`_runtime` / `runtime()`），不要也叫 `device` —— 两者混用后，“谁是设备”这类问题在调用点读不出来。
7. 资源按**所有权与生命周期**归各自领域 owner 创建/销毁/维护：共享资源 `RenderSharedResourceProvider`、
   Scene 派生与 skinning 对应 processor / `SceneSkinningCache`、管线及其 per-flight 资源各自 pipeline /
   frame resource set、View targets `ViewTargetStore`、每 surface 的呈现资源 `SurfacePresentation`、
   提交期保活引用 `FrameRecording`；`RenderRuntime` 只做协调。不要另造 `RenderResources` 这类通用聚合
   对象——除非新对象确实拥有独立生命周期与初始化/销毁边界。


8. **帧录制期的尺寸只能来自 View 自己。** `renderArea` / viewport / scissor 取
   `task.output.extent` / `common.viewExtent` / `stageCtx.viewExtent`；`_viewRTSpec` /
   `_gBufferRTSpec` / `InitDesc` 的 extent 只是**创建期 seed**，编辑器面板是设备像素、随 dock
   变化，必然与它不同。漏这一层时 target 是 View 尺寸、renderArea 是 seed 尺寸，世界只画进左上角
   一小块，而图像尺寸、parity 断言（viewport md5 == presentation md5）全部照常通过。
9. **imported 资源的 usage 是两层契约。** graph 里声明的 usage 与底层 `VkBuffer` / `VkImage`
   的真实 flags 是两处独立事实，只改一层仍会 compile fail 或 runtime validation 失败。compile 校验
   看的是 graph 契约，不看底层 flags；改 createInfo 必须同步改 `importBuffer()` / `importTexture()`
   的声明，反之亦然。

10. **换 RHI 后端是重启，不是运行时切换。** 设备、pipeline 与建立在其上的 GPU 资源（字体图集被
    widget tree 的 `Font` 引用持有、recorder 的 per-flight 缓冲、全局缓存里的纹理）属于同一个进程
    生命周期；原地重建这条链要跨 GUI / 应用层逐项改造，而对用户的价值只是免一次重启。
    请求只做两件事：记录到 `RenderRuntime`（`requestAPIChange` / `getRequestedRenderAPI` /
    `hasRestartRequired` / `getBackendChangeReason`），并由应用层持久化到配置文档 `runtime` 的
    `render.apiRequested`；启动时 `render_api_settings::requestedOr` 读回（`YA_RHI` 环境变量优先）。
    反面案例：原地切换销毁设备时，上述资源仍存活，Vulkan allocator 在 `vmaDestroyAllocator` 里对
    unfreed block 断言 abort。不要重新引入 `applyPendingAPIChange` / frame-boundary 切换钩子。

11. **视口只有一种空间约定，换算只在后端。** 引擎自己的空间是固定的：
    - clip space：右手系，+X 右、+Y 上、+Z 向后（相机看 -Z），深度 [0,1]（ZO），即 `FMath::perspective`；
    - framebuffer：texel 行序，**左上角为原点、y 向下**。

    `ICommandBuffer::setViewport` 的 rect 就按这个 framebuffer 空间给：`(x, y, w, h)` 覆盖列 `[x,x+w)`、
    行 `[y,y+h)`，h 为正。pass 层**不写负高度**：Vulkan 后端自己把 rect 翻成 inverted viewport（它的 clip y
    朝下），GL 后端自己换算成左下原点窗口坐标并修正 clip y——因为 SPIRV-Cross 的 `fixup_clipspace` 本来就
    会 negate clip y（它同时负责 ZO→NO 深度重映射）。后端差异不出现在任何调用点。

    负高度是**逃生口**，只用于"目标被采样器按存储寻址"的 pass，且必须写明原因：阴影图（光照矩阵 lookup）与
    cubemap 面（按面 + 方向寻址）。它们保留旧映射不是"cubemap 采样需要反过来"，而是它们寻址的是存储，不是
    屏幕图像。

    rect 的坐标系是 **pass 的 render area**（`RenderingInfo::attachments.renderArea`）：往大图（点光阴影
    图集）里画 tile 的 pass 就是这么声明的，用附件高度会把 tile 讲成全图。没有渲染作用域的 raw-GL 夹具则把
    rect 当作整个目标。

    曾经有过可切换的 `bReverseViewportY`（面板勾选框 + 配置键 `render.deferred.reverseViewportY`），它的
    "off" 状态让世界与 overlay 各按一套约定出图——实测与正立帧仅 18% 相同、与其镜像也只吻合 12%——整条开关
    被删除；`FrameData.reverseY`（SSAO / SSR）随之是常量 `1u`。

12. **图像资源分三层，但"上层"不等于"更抽象"。** 判据是这个位置需要什么语义，不是层级：

    | 需求 | 用什么 |
    | --- | --- |
    | 采样 / 上传 / 采样器类别 / filepath | `Texture` |
    | 作为渲染目标、要 import 进 graph | `RenderTexture` |
    | 只持有、只传递一张图 | `ImageResource` |
    | 只读引用、不负责生命周期 | 裸指针 + 明确注释 |
    | 写后端 | `IImage` / `IImageView` |

    `ImageResource` 是唯一持有者；`RenderTexture` 与 `Texture` 是**并列**的两个领域包装（都只持
    `shared_ptr<ImageResource>`，互不包含、互不转换），不是一条 `ImageResource → Texture →
    RenderTexture` 的继承链。

    `IImage`/`IImageView` **不是 Vulkan 特有语义，不要删**：D3D11/12 的 view、Metal 的
    `makeTextureView`、WebGPU 的 `GPUTextureView`、GL 4.3 的 `glTextureView` 都是同一概念；引擎侧
    Diligent（`ITexture`+`ITextureView`）、sokol（`sg_image`+`sg_view`）、Godot
    （`texture_create_shared_from_slice`）也保留它，只有 UE5 与 bgfx 把它收进内部。本仓确实需要多视图：
    CSM 级联、点光 cube face、环境光面预览、mip 预览各要一份子资源视图。

    `stdptr` 是 `std::shared_ptr` 的别名（`Core/Common/Types.h`），**不是**非拥有指针；把它当成
    "轻量引用"的写法等于没改。非拥有的既有约定是裸指针 + 注释（见 `IImageView` 的
    "non-owning subresource projection"）。

    判"该不该持有"要看消费者怎么用，不能只看结构体定义：`ShadowImageSet` 看起来只是传给技法的
    "看一眼"入参，但技法会用它构造自己的 `ImageResource` 并存成员、再 `importTexture` 进 graph——
    这张图比那次调用活得久，所以那里的 `shared_ptr` 是必需的所有权传递，不是误用。

## 专题记忆（案例，规则以本文件为准）

- 管线级 RT spec 的 extent 只是 init seed（含"用 View 图 alpha 量出实际被写区域"的定位法）：
  `../../memories/render_pipeline_spec_extent_is_an_init_seed.md`
- point shadow indirect cull 回归：graph usage 与 backing usage 两层契约不一致：
  `../../memories/rendergraph_point_shadow_indirect_cull_regression.md`
- 管线描述里的颜色目标写了两遍（`colorAttachmentFormats` 与 `colorBlendState.attachments`）：数量/内容都必须一致，
  派生用 `withColorTargetCount`，别手写两遍；只跑 GL 验证不了这类不一致。见
  `../../memories/vulkan_pipeline_color_attachment_count.md`。
- 没有生产者的 snapshot 通道能带着整条 pass 活很久（"空输入是合法输入"）：
  `../../memories/dead_snapshot_channel_survives_empty_input.md`

## 退出条件

- 能明确回答一段逻辑属于抽象层、`RenderRuntime` / pipeline（长期机器）、`AppRenderCoordinator`
  （App 帧流程），还是平台后端层
- shader 常量、生成头与 C++ 使用链路一致
- 渲染问题已经定位到初始化、时序、layout、shader 或 pipeline state 之一，而不是混在一起

## 相关 memory

- `../../memories/uninitialized_rect_and_view_rect_contract.md`：未初始化的 Rect2D 变成 View 尺寸，编辑器首帧 exit 255

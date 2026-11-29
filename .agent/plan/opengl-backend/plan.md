# GL 后端与命令记录模型

## 目标

在同一个 RHI 下跑两条渲染管线（Vulkan 1.4 / 桌面 GL + GLES/WebGL），并把命令记录收敛成
**一个记录器、一个 sink**：

- `RHI/Core/CommandStream.h`：后端无关的定长命令数组（32 字节 POD）+ 边表，重放是平坦数组上的 switch；
- `RHI/Core/CommandBuffer.h`：唯一对外类型，命令是 inline 前推，**命令路径上没有虚函数**；
- `ICommandSink`：后端边界，只有 `execute/flush/getHandle/begin/end/reset/generateMipmaps`。

## 为什么现在换成这个（今天的缺陷位置）

`Engine/Source/Framework/RHI/0_include/RHI/Core/CommandBuffer.h` 今天仍带着
`#if YA_CMDBUF_RECORD_MODE`：同一个类名在宏的两支里是**两个不同的类**（一支非虚 inline 记录器，
一支 41 个纯虚）。由此产生的四件事都已经在今天的代码里成立：

1. 每个后端要把命令集声明并实现两遍（虚函数 override 与 `executeXxx`），两支已经漂移；
2. 两支共用的函数体靠手工搬出宏区，没有东西强制，于是记录支不链接；
3. 一个二进制装不下两种模式（不同宏值的 TU 看到不同类，ODR 陷阱），因此"GL 记录、Vulkan 立即"
   这种按后端的组合不可能；
4. 记录支用 `std::variant` 逐条装箱、每次描述符绑定和 push constant 各推一个 vector，
   **记录本身就在分配**，正好抵消记录要省的东西。

三条结论（已定）：命令模型以 CommandStream/ICommandSink 为准；`flush` 是可见性边界，只有
`generateMipmaps` 例外（它先 flush 再委托，因为要读此前上传产生的 base level）；记录与"立即"
是 flush 粒度（`YA_CMDBUF_FLUSH=frame|pass|command`），不是第二套实现。

## 分期

| 阶段 | 内容 | 验收 |
|---|---|---|
| S1 | 移植 `CommandStream`（POD Command + 边表 + 重放模板）与 `CommandBuffer` 门面 | 单测：32 字节、边表容量跨 clear 保留、稳态零分配；记录开销 < 5 ns/draw |
| S2 | `VulkanCommandSink`：把今天 `VulkanCommandBuffer` 的 41 个虚函数体搬成重放 switch | 全量测试绿；真实编辑器 exit 0 且同帧像素与迁移前一致 |
| S3 | 删掉宏与第二套类（`RenderCommand`、`#if` 两支） | `grep YA_CMDBUF_RECORD_MODE` = 0；命令路径无虚函数（除 sink 边界） |
| S4 | `GLCommandSink` + GL 设备/上下文/呈现面 | `--ya_vulkan=no --ya_opengl=on` 下经 RHI 命令路径真实出一帧（clear + 2D/GUI 兼容路径，取回像素数值）；不能创建上下文时如实报 |
| S5 | 后端选择贯穿（编辑器/RPC/窗口标题）、parity 截图对比 | 同一帧两后端差异可解释 |

## 不变量

- `CommandBuffer` 没有虚函数、没有模板参数，渲染图不需要按后端模板化。
- 后端虚函数面只有 `ICommandSink`。
- 被记录命令引用的资源必须活到 flush（整帧一次 flush 时即到帧末）。
- 参考实现：本仓库历史上一版 GL 后端按同一套设计实现过（`CommandStream.h` 813 行、
  `ICommandSink` 在 `CommandBuffer.h` 内）。**参考不是规范**：按今天 RHI 的类型名与所有权重写，
  逐条说明差异。
## GL 的能力目标（2026-11-29 决定）

**事实**

- macOS 的 GL 上限是 4.1（本机实测 4.1），且 Apple 不再提供更高版本。
- 今天的 deferred 管线依赖 SSBO 与 push constant：`Engine/Shader/Slang/DeferredRender/LightPass.slang` 的
  `StructuredBuffer<LightInstance>` 是 sett 0 binding 2 的图形 pass（非可选 compute）；
  `DeferredFrameGraphPasses.cpp` / `DeferredRenderPipeline.cpp` 都建 `EBufferUsage::StorageBuffer`；
  `Engine/Shader/Slang` 下另有 3 个 compute 与 6 个 SSBO shader。GL 4.1 两样都没有。
- `RenderCapabilities` 只有 `storageBuffer` 这类布尔位，没有 push constant 位，也没有任何
  `if (caps.storageBuffer)` 分支能绕开 LightPass 的 SSBO 绑定——即“能力不支持”今天无法被判红，
  只会表现成黑屏或 GL 错误。

**决定**

- GL 后端的目标是**兼容管线**：UBO、无 SSBO、无 compute，面向桌面 GL 3.3+ / GLES3 / WebGL2；
  frontier deferred 只由 Vulkan 承载。GL 不是“Vulkan 的等价替代”，而是可移植的那一条。
- 因此 GL 在 macOS 上的验收范围是：设备/上下文/呈现面 + 不依赖 SSBO/compute 的路径（clear、2D、GUI）。
  **HelloMaterial 全场景不在 GL 4.1 的验收范围**，不拿它当 S4 判据。
- 桌面 GL 4.3+ 能否跑 frontier 管线是独立课题，需要 Linux/Windows 机器验证，不作为 GL 后端存在的前提。

**由此产生的必补工作**

- `RenderCapabilities` 需要新增 push constant 能力位，并对 SSBO / compute 的使用做 gate；
  没有 gate 的“不支持”等于静默黑屏。
- 兼容管线的 shader 需要独立烘焙（去 SSBO/compute、push constant 映射到 UBO），属独立工程，不在 S4。
## 移植优先（2026-11-29 用户指示）

历史 main 上有一版**完整可用**的 GL 后端，与今天要的形状同源：它的 `ICommandSink` 声明在
`RHI/Core/CommandBuffer.h`，正是我们今天恢复的那套设计；后端侧有 device/state/proc/enums/error-checkpoint、
buffer/image/sampler/format/framebuffer/descriptor-set/render-pass/pipeline、sink、swapchain、surface context，
以及**已落地的 shader 烘焙工具链**（排列轴声明、Slang→GLSL 生成器、预编译程序、烘焙注册表）。

规则（改变默认做法）：

- **先移植，再决定是否重写。** 每个文件组按三问复审：①今天的缺口还在吗（给出今天源码位置）；②它的做法符合
  今天的所有权/职责模型吗，本仓库有没有等价机制；③它宣称修的和实际修的一致吗。逐组结论写进提交正文。
- 只有“不合理”才重写，并且必须写明理由；不合理的典型是：与本轮新模型冲突（例如命令面已换成 POD 命令流）、
  重复了今天更合适的权威实现、或把两件事耦合在一起。
- S4 已写的 `GLState`/`GLPipeline`/`GLRender` 等薄实现，凡被移植件取代的**直接删掉**，不并行保留两套。
- 烘焙必须按排列轴、一个排列一份程序 + `canonicalPermutationKey` 查表；**不采用把所有变体塞进一个程序**的写法。

移植顺序：

| 阶段 | 内容 | 验收 |
| --- | --- | --- |
| P1 | `GLProc`/`GLMissingEnums`/`GLErrorCheckpoint`/`GLDevice`/`GLState` | GL-only 构建 + 设备初始化 + 冒烟帧 |
| P2 | `GLBuffer`/`GLImage`/`GLSampler`/`GLFormat`/`GLFrameBuffer`/`GLDescriptorSet`/`GLRenderPass`/`GLPipeline` | 资源层替换掉现有 `OpenGL*` 薄件，构建 + 冒烟帧 |
| P3 | `GLCommandSink`/`GLSwapchain`/`GLRenderSurfaceContext` | 同一帧两个配置都过（GL-only / 双后端） |
| P4 | 烘焙工具链：排列轴、Slang→GLSL 生成器、预编译、烘焙注册表 | 至少一个声明的入口在 GL 上跑出真实画面；shader 失败必须具名 |
| P5 | 能力位与门控：push constant 位、SSBO/compute 的 gate | 不支持的 pass 在创建期判红，而不是黑屏 |
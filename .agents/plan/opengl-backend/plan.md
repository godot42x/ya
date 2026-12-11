# GL 后端与命令记录模型

> 注：本文里的 `--ya_vulkan=no --ya_opengl=on` 是当时为了让 GL 源码进图而写的单后端配置。今天两个后端
> 默认同时编进同一份产物、由 `--render-api` 在运行时选择，这些命令只作为当时的记录，不要再照着配。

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
- 因此 GL 在 macOS 上的验收范围是：设备/上下文/呈现面 + 不依赖 SSBO/compute 的路径（clear、2D、GUI），
  以及兼容管线的 3D 场景；最终验收口径见 P4 修订——Vulkan 能渲染的场景在 GL 上也要完整验收。
- 2026-11-30 更正：上一版“HelloMaterial 全场景不在 GL 4.1 验收范围”已被用户指示推翻。GL 默认走 forward
  （compatible tier），不要求 deferred 在 GL 上等价。
- 桌面 GL 4.3+ 能否跑 frontier 管线是独立课题，需要 Linux/Windows 机器验证，不作为 GL 后端存在的前提。

**由此产生的必补工作**

- `RenderCapabilities` 需要新增 push constant 能力位，并对 SSBO / compute 的使用做 gate；
  没有 gate 的“不支持”等于静默黑屏。
- 兼容管线的 shader 需要独立的 GLSL 方言生成（去 SSBO/compute、push constant 变 uniform），属独立工程，不在 S4。
## 档位模型（2026-11-29 定稿）

三个词各有唯一真源，不再引入第四套词汇：

| 词 | 是什么 | 真源 |
| --- | --- | --- |
| `RenderCapabilities` | 设备事实，构造期查询一次 | `RHI/Render.h`，后端如实上报（DEP-01 的唯一判据） |
| Tier | 一份**具名 capability 组合** + 对应的 pass/变体集合；烘焙期选择，可多档烘焙后运行期选 | 一行 profile；`frontier` = compute + storageBuffer + drawIndirect + …，`compatible` = 其余设备能跑的集合 |
| Technique | Tier 内用户可选的实现（Deferred / Forward+ / Forward） | 同一张 profile 的实现名，不是第二种能力判断 |

- 没有「每材质 shading model」：材质只声明它需要的 capability 谓词（例如「需要 SSBO 光照列表」），由 Tier 的 capability 组合决定可用 / 降级 / 拒绝。UE 的 SM1/SM3/SM5 只是"按 feature 分级"的参考，不引入自己的等级名字。
- 新增能力只有一条路径：加 `RenderCapabilities` 字段 + 后端如实上报；新增档位只有一条路径：加一行 profile，不改共享 pass（EXT-02）。
- P4 的烘焙表按 `Tier × Technique` 组织；共享层不出现 tier 宏或按档位分支的运行时 `if`（DEP-01）。

### 能力差异的表达方式（2026-12-01 定）

同一件事在 capability 不同的设备上落到「一份源、多份烘焙产物」，而不是「在共享层抹平」。

- **允许**：绑定种类变体轴（先例 `YA_SKINNING_TEXTURE` 与 `Skinning.slang` 的
  `loadSkinningBoneMatrix`）、具名降级（先例 `PointShadowIndirectRenderer::_bSupported`）。
  两者都在烘焙期展开，运行期没有分支。
- **禁止**：为了让 compatible 档跑通共享 pass，把 frontier 的传输方式改成 compatible 上限所允许的那种
  （例如把光照实例表从 SSBO 换成定长 UBO）。它让 frontier 承担 compatible 的代价，而且换不掉 compute：
  macOS 的 GL 4.1 永远没有 compute，点光阴影剔除仍只能走具名降级，结果是「看起来完整、实际仍残」。
- **不采用**「每后端一份 shader 源」：本仓的结构性保证是同一份定义被多处引用、按构造一致
  （`LightInstance.slang` 的注释即为此而写）。双写会把这条保证换成若干手工同步点。

### GL 上是否实现 deferred（2026-12-01 裁决）

- 现状：compatible GL 无 SSBO、无 compute、无 indirect。deferred 自身的 SSBO 面只有一处灯实例表
  （`DeferredFrameResourceSet` 的 `set 0 binding 2` / `LightPass.slang` 的 `uLightInstances`，
  它自述长度，即无界）；WorldProbe 与 PointShadow 的 SSBO 已被 `isSupported()` 具名降级覆盖。
- **裁决：维持 forward-only，不实现 GL deferred。** compatible 档的 Technique 只有 Forward；
  `--render-api opengl --pipeline deferred` 在启动前给出可执行提示并退出，不再走到断言。
- 重开条件（满足其一，且只按绑定种类变体轴做：新增 `YA_LIGHT_TEXTURE` 轴 + texel 上传路径 +
  前缀上限常量，frontier 产物逐字节不变）：
  1. 有内容只在 deferred 下正确、且必须在 macOS GL 上跑；
  2. 需要 GLES3/WebGL2 出货 deferred；
  3. 在 Linux/Windows 桌面 GL 4.3+ 上验证 frontier 管线（独立课题，见上）。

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

移植顺序（按“今天缺什么”排，不按历史文件清单排）：

| 阶段 | 内容 | 验收 |
| --- | --- | --- |
| P1（已完成） | `GLProc`/`GLUnimplemented`/`GLErrorCheckpoint` | GL-only 构建 + 冒烟帧（入口装载的变异验证） |
| P2b | `GLRenderPass`/`GLFrameBuffer`/`GLPipeline` + 设备 `glslVersion`/`glslDialect` | 4×4 FBO clear 后 `glReadPixels` 逐字节断言；最小 program 建管线并绑定；需要更高 GLSL 版本的程序产生具名错误 |
| P2a（待激活） | 资源层 ES 修正五项（见下） | 仅在 Emscripten/GLES configure 下才可判红 |
| P3a | `GLDescriptorSet`（含 descriptor helper）+ `GLCommandSink` 替换 | sink 用例扩到覆盖 descriptor 绑定 |
| P3b | `GLDevice`/`GLSwapchain`/`GLRenderSurfaceContext` 接呈现面缝，同笔删薄件 | 冒烟帧 + present 路径两配置都过 |
| P4 | 运行时生成：排列轴、`slang → SPIR-V → GLSL` 生成器（唯一实现）、按 key 缓存与热重载；打包烘焙复用同一实现 | 至少一个声明的入口在 GL 上跑出真实画面；改 `.slang` → reload → 画面变；shader 失败必须具名 |
| P5 | 能力位与门控：push constant 位、SSBO/compute 的 gate | 不支持的 pass 在创建期判红，而不是黑屏 |

P2b 的边界（2026-11-29）：管线的**程序来源只留一个接缝**——今天接原始 GLSL 源码（用例与冒烟帧用），P4 接运行时生成器（打包时同一实现产出烘焙产物）。
排列 key 查表、push constant 打包、无 SSBO 时的 skinning 置换三项依赖生成器，随 P4 落地；P2b 不预留半实现，
验收口径写“能编译链接真实 GLSL + 按 desc 设置固定功能状态 + 版本不匹配时具名拒绝”，不写“能服务引擎材质”。

## P4 修订（2026-11-30）

**编辑器/运行时不是烘焙**：桌面 GL 在编辑器里必须能「改 `.slang` → reload → 画面变」，因此程序来源是**运行时生成**
（`slang → SPIR-V → GLSL`，`spirv-cross` 已在引擎内常驻），不是生成期固化的注册表。生成期窗口（xmake codegen）
只保留 SPIR-V 与反射，不产出编辑器消费的 GLSL。

**烘焙只在打包**：打包产物不能依赖开发机工具链，所以在打包期预生成 GLSL；但**必须复用同一份生成实现**，
否则编辑器与出货会变成两套变换链（本项目反复清的问题）。离线烘焙「逐字节不变」是抽取该实现时的判据。

**热重载**：`cacheKey()` 要含源码哈希（今天只有 name/entry/stage/defines），reload 只重编受影响的 shader，
不重启、不重链。

**第一片**：一个全屏三角用同一条运行时链在 GL-only 构建里出像素（离屏 FBO 逐字节断言）；随后 2D/GUI
（前置：`ScreenDraw` 的 defines 要带屏内采样轴、GL buffer map 曾返回 null），最终验收是 **Vulkan 能渲染的
场景在 GL 上也要完整验收**，不是“能出一帧”。

### 2026-11-30 执行口径

- **GL 默认 forward**：`--pipeline` 在建管线前决定首帧；GL → Forward、其余 → Deferred，显式参数覆盖。
- **push constant**：Vulkan 保留；GL 由后端翻译成程序 uniform（`emulatesPushConstants()`），上层 pass 不按能力位分支。
- **蒙皮**：GL 用 RGBA32F 纹理调色板（同一 set/binding 换类型），Vulkan 保留 SSBO。
- **set 索引**：只由 pipeline layout 的有序数组决定；`DescriptorSetLayoutDesc::set` 已删除。
- **点光阴影**：GL 支持 cube-array 图像；compute/indirect culling 不仿真，遇阻时具名拒绝或另定回退。
- **调试图元**：兼容档无几何阶段，按阶段名拒绝；替代画法待定。

删除兜底件的时机：`_framebuffers`（texture→FBO 表）随 P2b 的 `GLFrameBuffer` 一起删，那时它服务的路径有了真实现；
`_fallbackCommand` 不删——它在 `GLRender` 里，被 `IRenderSurfaceContext::presentFallbackCommand()` 用于 present，
要等 P3b 的 surface context 被替换时才换新的。两者都不在 sink 里。

### 资源层是互补，不是超集（2026-11-29 更正）

逐项对完两版资源层实现：**“我们写的是薄件、历史是超集”在资源层不成立**，两边各有一半。

- 今天有、历史没有：压缩格式上传（BC1/3/4/5、ASTC 4x4..10x10、sRGB 变体共 15 种）、桌面走真
  `glMapBufferRange`、half-float 上传修正、现有 `IImage` 契约（`getCompatibilityLayout`，无 `EImageType`）。
- 历史有、今天没有：ES3 守卫（无 border clamp、无 sampler LOD bias 时具名降级）、设备属性（BGRA external 要
  `EXT_texture_format_BGRA8888`，cube map array 是 GL 4.0+/ES 3.2）、`GLMissingEnums` 拼写表。
- 结论：资源层**不整文件替换**，只并入历史中今天确实缺的部分；历史那套 WebGL2 用的 CPU shadow 缓冲映射
  只作为将来的替代实现记在这里，不进代码（今天没有消费者，且会换掉更快的路径）。

待激活：资源层 ES 修正。激活条件=出现可跑的 Emscripten/GLES configure，且该配置下存在能判红的用例。五项：

1. BGRA external 改走 `EXT_texture_format_BGRA8888` 设备属性（桌面恒真也写成查询结果，单一真源）；
2. cube map array 的设备属性；
3. 采样器无 border clamp 的具名降级；
4. 无 sampler LOD bias 的具名降级；
5. WebGL2 无缓冲映射时的 CPU shadow 替代实现。

五条的共同点是“桌面恒真/恒有”，判据只能来自 ES 运行时；在没有 ES configure 的机器上落它们，等于给自己发一张
无法兑现的验收单。

排序原则：**“今天真正缺的能力”优先于“历史里有的能力”**。渲染 pass / 帧缓冲 / 描述符在今天的 GL 后端不存在，
所以它们排在资源层 ES 修正之前。
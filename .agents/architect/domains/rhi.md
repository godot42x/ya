# 图形接口域（RHI）

范围：图形 API 抽象、平台无关后端部分、具体后端、shader 生成链中的平台接口。
对应 target：`ya-rhi`、`ya-rhi-backend-common`、`ya-rhi-vulkan`、`ya-rhi-gl`。
遵循规则与权限见 [README](../README.md)；依赖上界见 [system.md](../system.md) `SYS-DEP-03`。

---

## 条款

### RHI-INV-01 图像 row 0 是画面顶行，视口 Y 轴向下

- 状态：目标（批准 2026-12-01）
- 规则：
  - 每个后端交给 RHI 的图像，存储第 0 行是画面顶行、第 0 列是画面左列。适用于场景色/深度/法线、全屏链的中间目标、呈现图，以及 `copyImageToBuffer` 的输出字节。
  - 视口与 scissor 矩形用左上角 `x/y` 加正宽高表达，Y 轴向下。上层只给矩形，不给方向。
  - shader 从存储 UV 还原位置只有一套无条件公式：`clipPosFromStorageUV(uv) = float2(uv.x * 2 - 1, 1 - uv.y * 2)`。不存在按后端的第二套。
- 理由：D3D11/12、Metal、WebGPU、Vulkan 原生都是该约定，GL 是唯一左下原点的异类；选多数约定，适配成本只落在 GL 一家，且与引擎 2D 已有的左上原点一致。反过来选 GL 的约定，就要在两类 2D 内容、所有屏幕空间 shader 与全部回读上各加一层补偿。
- 验证：test:`GLViewportOrientationTest`（四类内容各一条 row 0 探针）；lint:`rhi-viewport-direction`；review
- 偏差：
  - GL 后端的 `ViewportConventions::sceneReverseY` 为 false，场景链存储方向与 VK 相反。
  - `GLCommandSink::copyImageToBuffer` 的 `flipRowsInPlace` 承担了"GL 渲染结果一律上下颠倒"的全局假设。
  - shader 生成链注入 `ya_rhi_viewportYSign`，把方向带进了每个顶点程序。

### RHI-RESP-01 方向换算只发生在后端的视口矩形，一个后端一个位置

- 状态：目标（批准 2026-12-01）
- 规则：
  - GL 后端的唯一换算点是 `glViewportForGL` 与它产出的视口符号：矩形按 RHI 给定值下发，翻转由顶点阶段乘上该符号完成——桌面 GL 的 `glViewport` 不接受负高度，不能靠视口本身翻。`glViewport` 在整个 GL 后端只允许在这里被调用。
  - 适用面是视口链：场景色/深度/法线、全屏链、呈现图。离屏数据目标（阴影、LUT、cube face）不属于画面，按矩形原样下发正高度——cube face 的内部朝向是硬件约定，翻转会破坏按方向采样；阴影与 LUT 的采样由同一投影推导，本就会抵消。因此这里的分界是「画面 / 数据」，不是「方向」，且只有一个 bool 表达它。
  - 负高度视口会镜像光栅器看到的绕序，因此 `glFrontFace` 是这条换算的组成部分，由 `GLCommandSink` 依据同一个视口符号推出；它是实现细节，不接受 pipeline 描述之外的第二处输入，也不出现在公开词汇里。`glFrontFace` 只允许在 `GLCommandSink` 里被调用。
  - Vulkan 后端按矩形原样下发正高度视口（其 framebuffer 原点在左上，NDC +1 已落在 row 0），不做补偿。
  - 投影矩阵由上层按右手系 Y-up 构造；后端不得改写它，`FMath::perspective` 内不得出现后端分支。
  - 顶点阶段那次 `gl_Position.y` 乘法就是 GL 的换算本体（桌面 GL 不接受负高度视口），不是 policy：
    该 uniform 只允许由 `ShaderGLSL` 生成器产出、由 `GLCommandSink` 上传，生成器不接受开关；
    其他 shader 不得读任何方向量，也不得出现 `#if defined(YA_GL)` 分支。
- 理由：换算点一旦多于一个，就出现"某处翻、某处不翻"的混态；混态里不存在能同时正确的全局补偿，只能靠逐点重新表态，成本随消费者数量增长。把换算压到一个矩形函数上，后端内部就没有第二种说法。
- 验证：lint:`rhi-viewport-direction`；test:`GLViewportOrientationTest`（同一 pipeline 描述在两个后端看到同一组可见面）；review
- 偏差：生成器注入 `ya_rhi_viewportYSign`；`RenderingInfoUtils` 的四个 `set*Viewport` 仍按 `ViewportConventions` 的 bool 决定传不传负高度。

### RHI-RESP-02 回读返回图像行序，后端不替画面"扶正"

- 状态：目标（批准 2026-12-01）
- 规则：
  - `copyImageToBuffer` 的输出字节按图像行序，row 0 在前，与图像在 GPU 上的存储顺序一致。后端不得为了"让图看起来是正的"再翻一次，上层也不得假定回读结果与画面方向相反。
  - 因此 `flipRowsInPlace` 这类全局行翻转删除，不迁到第二个位置。
  - 唯一允许的、与显示绑定的翻转是 `blitPresentationImage`：呈现图 row 0 是画面顶，GL 默认帧缓冲 row 0 是窗口底，用负源高度一次性落位。它属于"送到窗口"这一步，不属于回读。
- 理由：回读是数据搬运，不是显示。让回读顺手改方向，等于在 RHI 里埋一条"读出来的图和存进去的图不一样"的隐式规则；一旦某些图像不再颠倒，这条规则就只对一半图正确。
- 验证：test:`GLViewportOrientationTest` 的回读探针（写入已知渐变，读回断言 row 0 是顶）；review
- 偏差：`copyImageToBuffer` 当前对全部 CPU 回读调用 `flipRowsInPlace`。

### RHI-INV-02 方向不是能力位，公开词汇里不存在"按内容类别翻不翻"

- 状态：目标（批准 2026-12-01）
- 规则：
  - `RenderCapabilities` 不含视口方向字段；`ViewportConventions` 及其四个 bool、`setViewportAndScissor` 的方向参数、四个 `set*Viewport` 之间的方向差异全部删除。
  - 四个 `set*Viewport` 入口只表达内容契约（这是场景 / 屏幕空间 / 全屏 / 离屏），交给后端的是同一件事：一个左上原点的正矩形。它们之间的区别只剩下"哪类内容"的语义，不允许再携带方向。
  - 公开头里不得出现 `ReverseY`、`viewportYSign`、`bFlipY`、`flipRows` 这类名字。
- 理由：一个不变量如果需要四个 bool 来描述，它就不是不变量。四个 bool 让混态在类型上合法，而混态正是这轮反复的根源。
- 验证：lint:`rhi-viewport-direction`（符号与调用点）；review
- 偏差：`RenderDefines.h` 的 `ViewportConventions`、`RenderCapabilities::viewport`、`RenderingInfoUtils.h` 的 `setViewportAndScissor(..., bReverseY)`。

### RHI-DEP-01 导出标注与定义必须同属一个模块

- 状态：提议（2026-12-04）
- 规则：一个公开头里出现的模块导出宏，只能是提供该头所属模块自己的那个宏。被 `_API` 标注的声明，其定义必须在同一模块内。引用别的模块的类型不受限，但如果某个成员函数的定义在别的模块，该声明不能留在本模块的头里。
- 理由：导入/导出方向按模块解析（构建侧私有、消费侧仅依赖方可见）。声明若留在非拥有模块，该模块自己的 TU 拿不到这个宏，只能靠空值兜底编译，于是「不知道方向」成为合法状态，方向错误不再报错。
- 验证：lint:`rhi-module-api-macro`（一个公开头只允许一种模块 API 宏）；review
- 偏差：`RHI/0_include/RHI/Render.h`、`Core/Pipeline.h`、`Core/DescriptorSet.h`、`Core/RenderPass.h`、`Core/Swapchain.h`、`Core/FrameBuffer.h` 共 14 处工厂声明由 `ya-rhi-backends` 定义却标注 `YA_RHI_BACKEND_API`；`RenderDefines.h` 的空值兜底让不调用它们的 TU 静默通过。评估与两条整改方案见 [review/rhi-factory-ownership-2026-12-04.md](../../review/rhi-factory-ownership-2026-12-04.md)。
- 关联：RHI-RESP-01

### RHI-INV-03 持久化的驱动缓存按管线形状声明命名

- 状态：成立（批准 2026-12-10）
- 规则：交给驱动持久化的管线缓存必须按「驱动缓存身份 + 管线形状指纹」命名。指纹只折叠
  **C++ 声明、反射看不见**的管线形状事实（当前是材质参数 set 的 binding 类型、数量与
  stage），并随声明在编译期变化；拿不到指纹就不持久化，只保留进程内缓存。
- 理由：SPIR-V 不表达描述符的 static/dynamic——那是 layout 的寻址方式，不是资源的种类——
  而 MoltenVK 的缓存键漏掉了这一位：为静态布局编译的 pipeline 会被交回给动态布局的创建
  请求，静态 binding 没有动态偏移，于是每个 draw 都读 descriptor 基址（slot 0），画面静默
  错。反射补不上这个位，所以只能由声明侧提供并参与命名。
- 验证：`MaterialParamBindingsTest` 固定折叠值，改一个 binding 的 `descriptorType` 即红
  （变异自检：改成 `UniformBuffer` 后两条用例红，改回绿）；
  `run_backend_parity.py --require-identical` 在暖缓存下两端逐字节相同
  （exact=1.000000 / max=0）；冷启动与暖启动的日志带同一个 shape 十六进制串。
- 偏差：无。
### RHI-INV-04 描述符布局与 shader 反射对账

- 状态：成立（批准 2026-12-10）
- 规则：建管线时必须用该管线各 stage 的反射结果核对调用方传入的 descriptor set layout：
  反射出的每个 uniform block 与采样图像都必须被声明，种类要兼容（block 接受
  `UniformBuffer` 或 `UniformBufferDynamic`），数组 `descriptorCount` 不能小于 shader
  索引的范围；不符即具名拒绝、不建管线。声明得比 shader 读的多是允许的（pass 之间共享
  超集布局）。反射必须无条件执行，不能只在某个配置开关打开时才跑。
- 理由：布局写在 C++、绑定来自 SPIR-V，两者之间原本没有任何东西保证一致；不一致不会报错，
  只会读错绑定（`RHI-INV-03` 那次事故就是这条的一个变种）。反射单侧派生也不成立：SPIR-V
  不表达 static/dynamic，且现有 shader 的 set 编号并非都从 0 连续
  （`ShaderReflection::merge` 会具名拒绝），所以两侧都要写，并用这道对账把它们钉在一起。
- 验证：`LayoutReconciliationTest` 5 条（含变异自检：关掉种类或 count 判定即红）；阴性对照
  ——把材质参数 binding 从 0 改成 5，启动即出现
  `layout disagrees with the shader -- ... set 2 binding 0, but no layout declares it` 并拒绝
  建管线，恢复后全量 2341 例与双端逐字节探针全绿；冷启动 5 帧实测 0.92s（改前 0.89s，属
  组内噪声）。
- 偏差：无。
---

## 各层职责

| 层 | 该做 | 不该做 |
| --- | --- | --- |
| RHI 公开词汇 | 只定义左上原点、正宽高的矩形；图像行序即画面方向 | 不出现方向参数、方向能力位、按内容类别的方向开关 |
| OpenGL 后端 | 在 `glViewportForGL` 一处转负高度；在同一符号上推 `glFrontFace`；`blitPresentationImage` 负源高度落窗口 | 不改投影矩阵、不在回读里翻内容、不在别处调 `glViewport`/`glFrontFace` |
| Vulkan 后端 | 按矩形原样下发正高度视口；回读与呈现直通 | 不为对齐 GL 做二次翻转、不读 GL 的方向标志 |
| shader 生成链 | 只翻译语义；产出 GL 换算所需的那一次 `gl_Position.y` 乘法 | 不接受方向开关、不出现后端宏分支、不读第二份方向状态 |
| RENDER 层 | 按内容类型调四个 `set*Viewport`，传左上原点矩形 | 不查后端、不传 bool、不给 shader 传方向、不为某个 pass 单独翻 |
| 2D / GUI | 继续用左上原点屏幕投影 | 不因为 3D 改约定而反向补偿；2D 本来就是该约定的原生用户 |
| 截图 / 调试回读 / 编辑器 | 按返回的行序直接使用 | 不在消费侧翻行、不假设"GL 的图是倒的" |

## 门禁

| 编号 | 形式 | 判据 | 红的样子 |
| --- | --- | --- | --- |
| G1 | lint `rhi-viewport-direction` | `ViewportConventions`、`ReverseY`、`viewportYSign`、`flipRowsInPlace` 出现在 `Engine/Source` 或 `Engine/Shader` | 任一符号再次出现 |
| G2 | lint `rhi-viewport-direction` | `glViewport(` 只允许在 `GLPipeline.cpp` 的 `glViewportForGL`；`glFrontFace(` 只允许在 `GLCommandSink.cpp` | 第二个调用点 |
| G3 | test `GLViewportOrientationTest` | 四类内容（场景色、深度、全屏中间目标、呈现图）各一条 row 0 探针；同一 pipeline 描述在两后端的可见面一致 | 任一类 row 0 不是画面顶 |
| G4 | test 回读探针 | 写入已知竖直渐变，`copyImageToBuffer` 后 row 0 是渐变顶端 | 行序反向 |
| G5 | 像素门禁 | 同一场景、同一配置，两后端的 viewport 与 presentation 截图逐字节一致 | 任一张不一致 |

G1/G2 是新增检查，随本条款落地实现；G3/G4 落在 `Engine/Test/Source/Windowed/GLViewportOrientationTest.cpp`；G5 沿用现有截图对比流程。
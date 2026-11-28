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
| S4 | `GLCommandSink` + GL 设备/上下文/呈现面 | `--ya_vulkan=no --ya_opengl=on` 下真实出一帧；不能创建上下文时如实报 |
| S5 | 后端选择贯穿（编辑器/RPC/窗口标题）、parity 截图对比 | 同一帧两后端差异可解释 |

## 不变量

- `CommandBuffer` 没有虚函数、没有模板参数，渲染图不需要按后端模板化。
- 后端虚函数面只有 `ICommandSink`。
- 被记录命令引用的资源必须活到 flush（整帧一次 flush 时即到帧末）。
- 参考实现：本仓库历史上一版 GL 后端按同一套设计实现过（`CommandStream.h` 813 行、
  `ICommandSink` 在 `CommandBuffer.h` 内）。**参考不是规范**：按今天 RHI 的类型名与所有权重写，
  逐条说明差异。

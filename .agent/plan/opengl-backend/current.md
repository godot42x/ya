# opengl-backend 当前状态

更新：2026-11-29

## 现在做到哪

- 命令模型已落地（S1–S3，`recover/46-command-stream-sink`）：`RHI/Core/CommandStream.h` 是 32 字节 POD 命令 +
  边表 + `replayCommands`；`CommandBuffer` 是具体类、`final`，命令路径零虚函数；唯一虚表是 `ICommandSink`
  （execute/flush/getHandle/begin/end/reset/generateMipmaps）；`VulkanCommandSink` 用 `apply*` + replay。
  `#if YA_CMDBUF_RECORD_MODE` 与第二套类已删；`ICommandBuffer` 名字随 130 文件改名一并退役。
- GL 车道：329（帧边界切换 + 可用性=可构造）、322（GL 资源层接进构建，GL-only 产物零 vk 符号）、
  323 前半（真实 GL 4.1 上下文，clear/readPixels/swap 已验）已入 main；presentation surface 留待 S4。
- 窗口化门拆分已完成（`recover/42`）：`test-windowed` / `test-windowed-present`，present 用例 7 个。

## 下一步

1. **S4**：`GLCommandSink` + `GLRenderSurfaceContext`/`GLSwapchain`/`GLRender`，把一帧经 RHI 画出来。
   sink 的 per-sink 缓存是错的——GL 只有一份上下文状态，缓存必须按上下文而不是按 sink 归属。
2. 删 `RHI/Backend/OpenGL/` 里的 legacy 文件（CommandBuffer/Swapchain/RenderPass/Pipeline/DescriptorSet/Render），
   它们不在 `ya-rhi-gl` 编译闭包里，S4 重写时一并清理。
3. 335 验收：GL-only 真帧 + 与 Vulkan 同场景像素对比（差异必须归零或逐条解释）。

## 未决/风险

- 命令模型留一条 TODO：记录期保活今天是生产者侧契约（`retiredResources` + `DeferredDeletionQueue`），
  录制期临时造资源却忘记 retire 没有断言能发现。
- `GUIWorkbench --gpu-shot` 输出黑图，属采集链缺陷，取证改用窗口截图；等工具链车道处理。
- `.agent/code-index/` 没有 RHI/render 页，新公开头 `CommandStream.h` 只能 `Index: exempt`；
  这是索引结构的既有缺口（audio/core/gui/resource/tooling 五页之外无渲染页）。
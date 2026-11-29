# opengl-backend 当前状态

更新：2026-11-29

## 现在做到哪

- 命令模型已落地（S1–S3，`recover/46`）：32 字节 POD 命令流 + 边表 + `replayCommands`；`CommandBuffer` 是具体
  门面、`final`；唯一虚表面 `ICommandSink`；`VulkanCommandSink` 用 `apply*` + replay。
- GL 设备/呈现面已落地（S4，`recover/47`）：`GLCommandSink`（无上下文状态）、设备归属的 `GLState`、
  `GLRender`/`GLSwapchain`/`GLRenderSurfaceContext`、FBO 动态渲染；`isRenderAPIAvailable(OpenGL)` 已翻正。
  一帧真实回读（clear + 三角 → flush → replay → 回读 → swap）在两个配置下都过，判据是像素内容而不是均值。
- 上一代 GL 模型 14 个文件 2990 行已删除（整文件注释状态，本来就不参与构建）。
- 能力如实上报：`storageBuffer=false`、`computeShader=false`、无 push constant。

## 下一步

1. **能力门控**（小、先做）：`RenderCapabilities` 补 push constant 位；SSBO/compute 的使用必须能被 gate。
   今天不支持的设备只会黑屏或 GL 错误，不会报“不支持”。
2. **S5 后端贯穿**：编辑器/RPC/窗口标题按实际后端显示，避免“以为在跑 GL 其实在跑 Vulkan”。
3. **兼容管线烘焙**（独立工程，需单独计划）：Slang → GLSL、去 SSBO/compute、push constant 映射 UBO。
   这是 GL 能跑引擎场景的前提；没有它，GL 只有设备与命令路径，没有引擎 shader。

## 未决/风险

- 双后端配置把 GL 源码折进 `ya-rhi-vulkan` 同一镜像（分派工厂与 `IRender` 的 RTTI 必须同镜像，
  独立 dylib 会形成链接环）。行为可接受，但命名应改成聚合目标。
- 命令模型：记录期保活是生产者侧契约（`retiredResources` + `DeferredDeletionQueue`），忘记 retire 无断言。
- `GLState` 多 sink 共用只由结构保证，无并发/多窗口专项用例；GLES3/WebGL2 与其他驱动未测。
- `.agent/code-index/` 没有渲染页，新公开头只能 `Index: exempt`。
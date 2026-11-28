# opengl-backend 当前状态

更新：2026-11-29

## 现在做到哪

- 决策已落：命令模型以 CommandStream/ICommandSink 为准（见 plan.md 的分期与不变量）。
- 今天 main 仍带 `#if YA_CMDBUF_RECORD_MODE` 的双类结构，41 个纯虚在 `ICommandBuffer` 上——S1/S2 就是替换它。
- GL 后端现状：`RHI/Backend/OpenGL/` 是当前 RHI 的虚函数模型，缺 Image/Sampler/RenderResourceFactory，
  `OpenGLRender.cpp` 整文件注释；不能当成品，S4 在 sink 就位后重写。

## 下一步

1. S1：移植 CommandStream + 门面（含 32B/零分配/记录开销三条单测）。
2. S2：Vulkan 侧把虚函数体搬进 `VulkanCommandSink`，用像素一致性与真实 run 证明迁移无行为变化。
3. S3：删宏与第二套类。
4. S4：GL sink + 设备/上下文/呈现面，先把一帧拉起来。

## 未决/风险

- macOS 上 GL 4.1 core 的上下文可用性要实测（CGL/NSOpenGL），不能创建时如实报"不支持"。
- 迁移期两套记录路径不得同时存在超过一个 S2 窗口，否则会出现两个真相。

# opengl-backend 当前状态

更新：2026-11-29

## 现在做到哪

- 决策已落：命令模型以 CommandStream/ICommandSink 为准（见 plan.md 的分期与不变量）。
- 今天 main 仍带 `#if YA_CMDBUF_RECORD_MODE` 的双类结构，41 个纯虚在 `ICommandBuffer` 上——S1/S2 就是替换它。
- S1–S3 在 `recovery/cmdstream`（worktree `ya-wt-rhi`）推进中；GL 车道（`recovery/opengl`）做到 329/322/323 后停在 sink 就位前。
- 2D 侧前提已完成：无 base-vertex 设备的写侧索引回填已入 main（`recover/40-render2d-index-base`）。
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
- `GUIWorkbench --gpu-shot` 在本机输出黑图（连 clear color 都没有），改动前二进制同 md5，
  与任何一次改动无关——它读的不是渲染目标。属采集链缺陷，暂用窗口截图（`screencapture -l`）
  取证；等工具链车道处理。
- 全量测试在 release 上报 40 红、debug 上 2185/2185 全绿；机制已钉死并单独成线：
  xmake 的 release 模式给非 shared 目标设 `symbols=hidden`，公开头里的 `inline static` 于是在二进制与
  dylib 各一份。见 [release-image-contract](../release-image-contract/plan.md)。

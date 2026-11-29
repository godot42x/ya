# opengl-backend 当前状态

更新：2026-11-29

## 现在做到哪

- 命令模型（S1–S3，`recover/46`）：32 字节 POD 命令流 + 边表 + `replayCommands`；`CommandBuffer` 是具体 `final`
  门面；唯一虚表面 `ICommandSink`。
- GL 设备与一帧（`recover/47`）：`GLCommandSink`、设备归属的 `GLState`、`GLRender`/`GLSwapchain`/
  `GLRenderSurfaceContext`；一帧回读按画面内容判定；`isRenderAPIAvailable(OpenGL)` 已翻正。
- 上一代 GL 模型 14 个文件 2990 行已删；能力如实上报（无 SSBO、无 compute、无 push constant）。
- 呈现面接口已落地（`recover/48`）：`INativePresentationSurface` + `recreateForAPI` + 窗口持有 GL 上下文，
  并修掉窗口重建泄漏与 SDL 视频子系统判定两个真 bug；P3 会把 `GLDevice` 一次性接到这道缝上。

## 下一步：改为移植优先

历史 main 的 GL 后端与本轮同源（同一 `ICommandSink` 设计），且完整得多（device/state/proc/enums、资源层、
88 KB 的 sink、swapchain/surface、以及 shader 烘焙工具链）。已按用户指示改成**先移植再判断**，顺序见
plan.md 的 P1–P5。S4 的薄实现凡被移植件取代即删，不并行保留两套。

## 未决/风险

- 烘焙禁止把所有变体塞进一个程序；按排列轴一个排列一份程序 + canonical key。
- 双后端把 GL 折进 `ya-rhi-vulkan` 同一镜像（分派工厂与 `IRender` RTTI 必须同镜像），命名应改成聚合目标。
- 记录期保活仍是生产者侧契约（`retiredResources` + `DeferredDeletionQueue`），忘记 retire 无断言。
- `recover/28-switch-audit-full` 指向一个不在 main 上的提交，图上多一个点，待整理。
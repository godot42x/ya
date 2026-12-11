---
name: ya-render-arch
description: YA Engine 当前渲染入口、应用帧编排、Vulkan 后端、shader 生成与 GPU 生命周期核查。
---

## 使用范围与依据

修改渲染管线、后端、View、提交或 GPU 资源时使用。已批准设计规则见 [architect](../../architect/README.md)，特别是 SYS-DEP-03 及其已记录偏差；这里提供当前源码入口和核查方法，不把现状自动升级为设计条款。

## 当前入口

| 问题 | 源码入口 |
| --- | --- |
| 产品一帧的顺序 | `Engine/Source/Applications/GameRuntime/0_include/GameRuntime/Render/AppRenderCoordinator.h` 与对应 cpp（`tick` / `record`） |
| 长期设备状态与录制步骤 | `Engine/Source/Framework/Render/Render3D/0_include/Render3D/RenderRuntime.h` |
| RHI 接口 | `Engine/Source/Framework/RHI/0_include/RHI/Render.h`、`RHI/Core/CommandBuffer.h` |
| 后端是否实际构建 | `Engine/Source/Framework/RHI/Backend/xmake.lua` 与 `Backend/Render.cpp` |
| 录制保活与完成交接 | `Render3D/Common/FrameRecording.h`、`RecordedFrame.h` |
| View 资源与发布 | `Render3D/Common/ViewTargetStore.h` |
| Graph 编译与执行 | `Engine/Source/Framework/Render/Graph/` |
| Shader 源和生成规则 | `Engine/Shader/`、`Engine/Shader/Shader.xmake.lua` |

表中的短头路径相对于 Render3D 的公开 include 根（`Render3D/0_include/`）。公开头只在模块 `0_include/<Module>/...`，不能根据历史类名猜路径。

当前只有 Vulkan 后端参与构建。`Backend/OpenGL/` 是历史源码；不存在当前可选的 `Backend/GL/` 目标。`RuntimeRenderContext`、`RenderDeviceState`、`RenderSubmission` 已改名，不能再当当前 owner；旧 `Renderer` 名称同样不能当定位依据。

## 修改时核查

- 先追踪 `AppRenderCoordinator::tick/record` 的实际顺序，再看 `RenderRuntime` 提供的机制；跨层改动对照已批准条款与偏差。
- 查具体能力、格式、usage、layout 与同步，不用某个后端曾经通过推定另一后端正确。
- View 的录制尺寸、呈现目标与窗口尺寸是不同输入，沿当前 View 声明追踪；创建期 seed 不代表当前输出大小。
- Graph 声明 usage 与底层 image/buffer 创建 flags 分别核对。Graph 验证通过不能证明底层 flags 或 GPU 同步正确。
- Graph callback 的 snapshot、handle 和参数有效期沿执行链核查，避免录制时回查可变 live scene 或 registry；合法空帧和无输出应按接口契约处理。
- GPU 生命周期按 [resource-lifetime](references/resource-lifetime.md) 检查，不以 shared_ptr 出现或函数返回判断完成边界。
- Shader-facing 类型只改 Slang 生成源与生成器。不要手写镜像结构或直接修 Generated 文件。
- 多窗口区分 host tick、device frame、flight、surface slot 和 acquired image，见帧索引参考。

## 按需参考

| 内容 | 文档 |
| --- | --- |
| 当前应用/机制边界、View 和 Graph 核查 | [architecture](references/architecture.md) |
| 资源、view、descriptor 与提交保活 | [resource-lifetime](references/resource-lifetime.md) |
| 五个计数器 | [frame-indices](references/frame-indices.md) |
| Slang 生成链 | [shader-pipeline](references/shader-pipeline.md) |
| 阴影测量与预算 | [shadow](references/shadow.md) |
| 后端支持边界与历史切换实验 | [backend-switch](references/backend-switch.md) |
| 命令录制历史实验与当前检查方法 | [command-recording](references/command-recording.md) |

历史 render/runtime 重组、GL 像素和耗时数字只作为对应版本的证据；需要恢复方案时重新核对当前声明、消费者和测试。

## 事故参考

- [RT extent 只是 seed](../../memories/render_pipeline_spec_extent_is_an_init_seed.md)。
- [Graph usage 与 backing flags](../../memories/rendergraph_point_shadow_indirect_cull_regression.md)。
- [颜色附件数量不一致](../../memories/vulkan_pipeline_color_attachment_count.md)。
- [没有生产者的 snapshot 通道](../../memories/dead_snapshot_channel_survives_empty_input.md)。
- [Rect 与 View 尺寸](../../memories/uninitialized_rect_and_view_rect_contract.md)。
- DLL 导出和跨模块状态见 [cross-platform](../cross-platform/SKILL.md) 与 [DLL 事故](../../memories/windows_dll_boundary.md)。

## 完成核对

说明改动 owner、实际后端、生命周期边界和测试范围；GPU 改动按风险运行真实应用与校验。声明“校验层无错误”前确认层实际加载。图像验证见 [visual-verification](../visual-verification/SKILL.md)，异常定位见 [debug-review](../debug-review/SKILL.md)。

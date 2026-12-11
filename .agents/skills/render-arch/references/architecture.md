# 当前渲染路径与核查方法

本页给出源码导航和实现核对方法。已批准设计规则、状态与偏差以 [architect](../../../architect/README.md) 为准；计划中的 AB/R 等编号是历史实施记录，不自动成为架构条款。

## 产品顺序与长期机制

当前 `GameRuntime/Render/AppRenderCoordinator::tick` 写出产品一帧的步骤：offscreen pump、flight、View 声明、Scene 提取、prepare/build、acquire、record、额外窗口、submit/present。`record` 展开中间录制过程，host extensions 和 UI snapshot 是显式输入。

`Render3D/RenderRuntime` 持有长期设备状态、pipeline/service、View target 与录制池，提供录制步骤，对帧顺序没有意见。检查改动是否意外改变了产品顺序、设备安全点或持有边界；不要再按已删除的 `RuntimeRenderContext` / `RenderDeviceState`，或旧 `Renderer` 名称，新建第二套协调入口。

`IRender` / `VulkanRender` 是 RHI 后端接口/实现。当前 `Backend/xmake.lua` 只构建 Vulkan 与 backend-common，OpenGL 源保留但未构建。

## View、Graph 与呈现

- 从 producer 的 View 声明追到提取结果和录制输入，核对身份、尺寸、相机与 Scene。不要从上一次 published 输出推定本次输入。
- host tick、device frame、flight、surface slot 和 acquired image 分开追踪，各环按实际完成条件复用，见 [frame-indices](frame-indices.md)。
- View target 的 allocation、generation、lease、publication 和 unregister 查 `ViewTargetStore`；录制保活查 `FrameRecording` / `FrameRecordingPool`。不能用“连续几帧没看到”替代生命周期契约。
- 录制时的 snapshot 和 resolved handles 要覆盖 callback 执行，Graph usage 声明与 backing 创建 flags 分别检查。
- 相机、View 输出、UI logical extent、window drawable 和 presentation image 不混用。resize 或 density 问题需要分别记录各输入，不能凭整帧哈希一致证明坐标正确。
- GUI snapshot 的生产与消费从当前应用路径核查；不要用历史中已删除的 live UI renderer 名称推导当前依赖。

## 资源和 shader

GPU 完成、descriptor/view 与临时参数的检查见 [resource-lifetime](resource-lifetime.md)。资源 resolve 与 offscreen 调度看当前 owner 和 job 的提交/完成接口，不把异步处理塞回组件更新的一次局部调用。

Shader 只通过 Slang 源和生成链修改，见 [shader-pipeline](shader-pipeline.md)。改布局、绑定、usage 或附件格式时同时检查生成头、实际 consumer 与 Vulkan 运行证据。

## 历史结论的使用

旧的世界管线拆分、UI、视口、backend restart 和 draw path 实验，保留在对应计划和 memories。恢复其结论前先核对当前类型、调用点与基线；不存在的符号和当时成功的 GL 路径不作为当前能力承诺。

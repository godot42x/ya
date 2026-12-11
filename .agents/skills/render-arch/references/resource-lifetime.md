# GPU 资源生命周期核查

区分三个时刻：CPU 参数最后一次被读取、对象最后一次被 record/encode/submit 消费、GPU 最后一次使用资源。后端会立即复制部分参数，也可能延迟读取其他对象；不要把所有栈参数一概要求活到 GPU 完成，也不能假定录制返回就可释放全部资源。

## 沿消费链查 owner

1. 对 image、view、descriptor、upload 内存和附件参数分别找持有者与失效操作。
2. 查看 `ICommandBuffer` 和具体 Vulkan 实现何时读取或复制参数；record 后仍借用的 CPU 数据必须覆盖最后消费点。
3. 资源句柄被录入提交后，由 frame/job/submission 或明确的长期 owner 保活至 fence/完成条件成立。局部 `execute()` 返回不是完成条件。
4. 查取消、异常、无输出、设备关闭和 deferred deletion；确认不会提前 retire，也不会因持有环永久泄漏。
5. owning 改 borrowed 时反查所有调用方，补足新 owner 和失效契约，按行为风险验证。

当前源码中的 `FrameRecording` 持有命令、上传/descriptor 分配和 keepalive；`FrameRecordingPool` 按 flight 管理复用。完成的录制交回 `RecordedFrame`，密封不等于已经 submit。判断安全要继续检查获取新 token 前的等待与完成时序，不能只看到容器就认为安全。

## View 与 Graph

- `ViewTargetStore` 管理 View allocation，提交保活覆盖被替换的 generation；查看发布成功、unregister 和 fence 后回收的实际路径。
- imported image view 要传递正确的 subresource range，并与 backing image、usage 和 layout 一致，不能拼来自不同 image 的 range 与 view。
- `IImageView`、descriptor write 和 attachment 包装不自动代表拥有底层资源；检查当前类型实际字段与消费者。
- 录制中途重建正在使用的 GPU 资源时必须证明同步和所有权成立；通常在明确安全点替换并保留旧 generation。

## 证据

选择覆盖改动的 offscreen、View resize/unregister、实际应用提交、退出和校验场景。Vulkan/MoltenVK submit 期崩溃的定位方法见 [生命周期事故](../../../memories/vulkan_submit_lifecycle_debug.md)。

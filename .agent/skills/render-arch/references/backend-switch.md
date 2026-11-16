# 后端支持与历史切换实验

当前实际构建只有 Vulkan。核对入口：`Engine/Source/Framework/RHI/Backend/xmake.lua` 与 `Backend/Render.cpp`；OpenGL case 未实现当前工厂路径，`Backend/OpenGL/` 只是历史源码。

CLI 或配置能解析某个 API 名称，不证明后端可用。日常验收使用当前构建支持的后端；提交门禁不要求 GL 声明，也不应用历史 GL 图像替代 Vulkan 验证。

## 历史经验

旧版本曾实现“请求后端、持久化配置、重启生效”，并做 Vulkan/GL 同帧比较。它说明：设备、pipeline、字体图集和跨层缓存等进程级资源，使原地切换需要完整生命周期设计；不能只销毁设备再继续使用旧资源。

旧 `RenderRuntime::requestAPIChange` 等 API 名称、runtime 配置键和两后端 md5 是当时证据。恢复多后端是能力变更，需重新核对配置、工厂注册、shader、GUI 资源与产品入口；本页不承诺旧接口仍存在。

新增支持时分别运行真实应用，记录请求/实际后端、构建配置、固定夹具、尺寸、warmup 和退出结果。跨后端图像选择适合语义的容差，不预设像素必须逐位相同。

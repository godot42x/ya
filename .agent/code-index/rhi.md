# RHI 功能入口

[返回总入口](README.md)。下列能力属于 RHI，业务模块直接引用公共入口；接口和行为以源码为准。

| 功能与职责 | 公共声明入口 | 实现入口 |
| --- | --- | --- |
| 呈现面：呈现路径（设备的面登记、后端 swapchain 与 surface context）只需要的窗口契约——能否出示、逻辑/像素尺寸、DPI、Vulkan surface 钩子、GL 上下文钩子（建/销毁/current/swap/取入口地址）；可被 .mm 包含，Vulkan/GL 句柄就地不透明声明 | [INativePresentationSurface.h](../../Engine/Source/Framework/RHI/0_include/RHI/Core/INativePresentationSurface.h) | 由各平台窗口实现，见下两行 |
| 原生顶层窗口：窗口策略（标题、chrome、最小化、显示、输入）加呈现面实现；GL 属性在此设置，GL 上下文由此创建；`recreateForAPI` 按渲染 API 重建窗口 | [NativeWindow.h](../../Engine/Source/Framework/RHI/0_include/RHI/NativeWindow.h) | [NativeWindow.cpp](../../Engine/Source/Framework/RHI/NativeWindow.cpp) |
| 渲染设备入口：按 `RenderCreateInfo` 建后端设备、启动面、命令缓冲与 surface context 生命周期 | [Render.h](../../Engine/Source/Framework/RHI/0_include/RHI/Render.h) | [Backend/Render.cpp](../../Engine/Source/Framework/RHI/Backend/Render.cpp) |
| 着色服务与热重载：`ShaderStorage` 是 desc 变成 SPIR-V 的唯一门（缓存、`generation()` 标记换过模块、`setLoadObserver` 在 load 成功后回调一次）；`ShaderHotReload` 监视调用方给的目录，文件变更时只重编命中文件的描述；消费者（如 `GLGraphicsPipeline`）在 `beginFrame` 用 generation 发现模块变化后懒重建，没有中央管线注册表 | [Shader.h](../../Engine/Source/Framework/RHI/0_include/RHI/Shader.h)、[ShaderHotReload.h](../../Engine/Source/Framework/RHI/0_include/RHI/Shader/ShaderHotReload.h)、[GLPipeline.h](../../Engine/Source/Framework/RHI/Backend/OpenGL/GLPipeline.h) | [Shader/ShaderHotReload.cpp](../../Engine/Source/Framework/RHI/Shader/ShaderHotReload.cpp)、[Backend/OpenGL/GLPipeline.cpp](../../Engine/Source/Framework/RHI/Backend/OpenGL/GLPipeline.cpp) |
| 图像资源与渲染目标声明：可采样/可作为渲染目标/可回读的一张图像只有一个资源类型 `ImageResource`（`createImageResource` 按 desc 或 `ImageResourceCreateInfo` 创建、`wrapImageResource` 包装已有 image/view）；像素只经由上传/写入动词 `uploadImageResource`、`uploadCubeMapImageResource`、`writeImageRegion`/`writeImageRegions` 进入存储，desc 构建器 `makeTextureImageResourceDesc`/`makeCubeMapImageResourceDesc` 是 usage 与 mip 级数的唯一出处；`Texture` 只是采样视图，`RenderTargetSpec` 只是附件与 extent 的声明，不持有句柄 | [ImageResource.h](../../Engine/Source/Framework/RHI/0_include/RHI/Core/ImageResource.h)、[TextureCreateInfo.h](../../Engine/Source/Framework/RHI/0_include/RHI/Core/TextureCreateInfo.h)、[RenderTargetSpec.h](../../Engine/Source/Framework/RHI/0_include/RHI/Core/RenderTargetSpec.h) | [ImageResource.cpp](../../Engine/Source/Framework/RHI/Core/ImageResource.cpp) |


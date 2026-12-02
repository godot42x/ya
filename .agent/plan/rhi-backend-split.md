# RHI 后端的 dispatcher 归属

状态：**已实现**。目标是把「能看见所有后端的 dispatcher」收进一个聚合 target，让每个后端 target 只带自己的实现。

## 问题

双后端同编后 `libya-rhi-vulkan` 多导出 167 个 GL 符号（`OpenGLContext::*`、`gl::*` 等）。原因不是链接器乱塞，
而是 `Backend/` 根上的 `Render.cpp`/`FrameBuffer.cpp`/`RenderPass.cpp`/`Pipeline.cpp`/`DescriptorSet.cpp`/
`Swapchain.cpp` 里写着 `#if YA_HAVE_VULKAN_BACKEND` 与 `#if YA_HAVE_GL_BACKEND` 两套分支，而这些 TU 目前归
`ya-rhi-vulkan`。同一批类于是在两份镜像里各定义一次，谁被取用取决于链接顺序。

画面暂时没有差异（双后端产物与单后端产物逐像素相同），但这是 12-01 那次双后端画面异常的同一方向。

## 参照

参考实现（只借结构，不搬实现）里已经这么分层：`Backend/` 根只剩后端无关的 glue，每个后端是一个目录加一个
target，唯一需要认识所有后端的 dispatcher 放在聚合 target 里，并在注释里写明判据：
**一个 dispatcher 只能由能看见它分发的每一个后端的模块来构建**。

## 目标结构

| target | 装什么 |
| --- | --- |
| `ya-rhi-backend-common` | 后端无关 glue：`Texture`、`TextureLibrary`、`STB`、`FrameBufferCompat` |
| `ya-rhi-vulkan` | 只有 Vulkan 的实现 |
| `ya-rhi-gl` | 只有 GL 的实现 |
| `ya-rhi-backends` | 跨后端的 dispatcher：`Render`、`Pipeline`、`DescriptorSet`、`RenderPass`、`FrameBuffer`、`Swapchain`，按需依赖上面两个后端 target |

依赖方向：消费方依赖 `ya-rhi-backends`（聚合），不直接依赖某个后端 target。

## 验收矩阵

三种配置都要能构建，不能只验默认：

1. 双后端（今天的默认）：构建 + 全量测试 + 两端出图与单后端产物逐像素相同 + 导出表里 `libya-rhi-vulkan` 不再有 GL 符号。
2. Vulkan-only（`--ya_opengl=no`）：构建 + 一次真实运行 exit 0。
3. GL-only（`--ya_vulkan=no`）：构建 + `--render-api opengl` 出图，证明聚合 target 在没有 Vulkan 时也成立。

## 不做的事

- 不搬参考实现里的 GL 代码本体，这次只调整归属。
- 不动 `Backend/OpenGL/` 与 `Backend/Vulkan/` 里的实现文件。
## 结果

| target | 内容 |
| --- | --- |
| `ya-rhi-backends`（新） | `Render`/`Pipeline`/`DescriptorSet`/`RenderPass`/`FrameBuffer`/`Swapchain` 这六个 dispatcher |
| `ya-rhi-vulkan` / `ya-rhi-gl` | 只有各自的具体类型 |
| `ya-rhi-backend-common` | `Texture`/`TextureLibrary`/`STB`/`FrameBufferCompat` |
| `ya-rhi` | 接口层 + `IRender.cpp` |

双后端配置下 `libya-rhi-vulkan` 的 GL 符号从 167 个降到 **0**（`nm -gU` 实测），双后端产物与拆分前逐像素相同，
全量 2259 通过、0 失败。三种配置（双后端 / Vulkan-only / GL-only）都构建通过，后两种各跑过一次真实出图。

一个容易误判的点：`GUIWindowManagerTest.DragOverlaySessionIsExemptFromFocusAndInput` 单独用 `--gtest_filter` 跑会失败
（SDL 要 Vulkan surface，这台机器的 portability 库不提供），但在全量里通过——它依赖前面用例初始化过的 SDL 状态，
不是回归。

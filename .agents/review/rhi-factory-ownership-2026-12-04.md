# RHI 分派工厂的归属（声明与定义分居两个模块）

2026-12-04。本文只给判断与两条整改方案，不含实现。对应契约提议 RHI-DEP-01。

## 一、现状事实（都在当前树里可查）

| 维度 | 今天的样子 | 位置 |
| --- | --- | --- |
| 分派工厂声明 | 14 处 `static YA_RHI_BACKEND_API ... create(...)` 写在接口层头里 | `RHI/0_include/RHI/Render.h`、`Core/Pipeline.h`、`Core/DescriptorSet.h`、`Core/RenderPass.h`、`Core/Swapchain.h`、`Core/FrameBuffer.h` |
| 这些函数的定义 | 全在 `ya-rhi-backends` 的分派 TU 里 | `RHI/Backend/{Render,Pipeline,DescriptorSet,RenderPass,FrameBuffer,Swapchain}.cpp` |
| 引入时间 | 同一笔提交完成「定义搬家 + 声明补标注 + 加空兜底」三件事 | `e8854786a`（2026-12-03）`[rhi] split dispatchers into ya-rhi-backends` |
| 空值兜底 | `#ifndef YA_RHI_BACKEND_API / #define / #endif` | `RHI/0_include/RHI/RenderDefines.h` |
| 混宏的公开头 | `Render.h`、`Pipeline.h`、`DescriptorSet.h`、`FrameBuffer.h` 同头出现 `YA_RHI_API` 与 `YA_RHI_BACKEND_API` | 同上 |
| `ya-rhi-backends` 的公开头根 | **没有**；`Backend/xmake.lua` 只有三处 `add_includedirs`（backend-common、Vulkan、OpenGL） | `RHI/Backend/xmake.lua` |
| 调用点 | 306 处 | 见下表 |

调用点分布：`IPipelineLayout::create` 70、`IDescriptorSetLayout::create` 61、`IGraphicsPipeline::create` 58、`IRender::create` 50、`IDescriptorPool::create` 17、`isRenderAPIAvailable` 13、`defaultRenderAPI` 13、`IFrameBuffer::create` 7、`IRenderPass::create` 6、`IComputePipeline::create` 4、`isRenderAPICompiledIn` 4、`ISwapchain::create` 2、`IMeshPipeline::create` 1。

同日已完成的前置改动：导出宏拆成 `YA_API_EXPORT_BUILD` / `YA_API_EXPORT_IMPORT`（`[core]` 导出宏按模块解析，不再按全局构建标志），RHI 四个 target 各用自己的宏（`[rhi]` 每个后端 target 用自己的导出宏）。**这两笔让下面这个问题从不可见变成可判定**：现在每个 TU 的命令行都写明了自己的模块是构建侧还是消费侧。

## 二、判断

**当前状态不是运行时缺陷。** 这些工厂的调用方都必须依赖 `ya-rhi-backends` 才能链接，依赖了就拿到 `_IMPORT`，方向是对的。空兜底只影响 include 了这些头却不调用这些函数的 TU（`ya-rhi`、`ya-render-graph`），它们确实不需要 `dllimport`。

**问题是结构性的**：一个头里声明了归属另一个模块的符号。代价有三条：

1. 一个公开头出现两种模块 API 宏，读者无法从文件判断这些符号归谁；
2. 空兜底把「不知道方向」变成合法状态，将来任何人往 `ya-rhi` 里加一个对 `IRender::create` 的调用，都会在 Windows 上以缺少 `dllimport` 的形式失败，而原因离现场很远；
3. 这条偏差会阻止「一个公开头只允许一种模块 API 宏」这条检查落地。

在 POSIX 上两个方向同义，所以这个偏差在 macOS/Linux 上测不出来，只能靠结构判断。

## 三、两条整改方案

两者都消除 14 处越界声明与空兜底，区别在于**谁承担「选择哪个后端」的知识**，以及**错误暴露在什么时机**。

### 方案一：工厂改为后端模块的自由函数

类型留在接口层，工厂声明搬进 `ya-rhi-backends` 自己的公开头：

```cpp
// RHI/Backend/Dispatch/0_include/RHI/Backend/Dispatch/PipelineFactory.h
YA_RHI_BACKEND_API std::shared_ptr<IPipelineLayout> createPipelineLayout(
    IRender* render, const PipelineLayoutCreateInfo& ci);
```

调用点从 `IPipelineLayout::create(...)` 改为 `createPipelineLayout(...)`。

`ya-rhi-backends` 目前没有公开头根，`Backend/0_include` 已被 `ya-rhi-backend-common` 用 `add_headerfiles("./0_include/**.h")` 整体认领，所以需要把 6 个分派 TU 收进自己的目录并新建公开头根（例如 `RHI/Backend/Dispatch/`）。

- 代价：306 处调用点改名、6 个 `.cpp` 移动目录、6 个新公开头、14 处声明从接口类删除、删除空兜底。
- 特点：**漏改会编译失败**，一次性全部暴露。公开 API 改名，但仓库当前没有对外 release，不存在兼容负担。

### 方案二：接口层自己拥有工厂（注册表）

`create` 留在接口类，实现也在 `ya-rhi`，后端在初始化时把具体工厂注册进来，`create` 查表。

注意这不是「在 `ya-rhi` 里写 switch」——`ya-rhi-backends` 已经依赖 `ya-rhi`，反向依赖成环，接口层无法 `#if` 到具体后端。switch 只能从编译期分支变成运行期查表。

- 代价：调用点不动；新增一条「后端必须在使用前注册」的初始化时序契约。
- 特点：**漏注册编译通过**，运行时 `create` 返回空。

## 四、建议

倾向方案一。唯一理由是错误暴露时机：它让「谁拥有这个符号」成为编译器能判定的事实，而方案二把同一条信息交给一条没有静态检查的时序约定。代价是一次性的机械改名。

## 五、待裁决

1. 采用方案一、方案二，还是维持现状（保留偏差与兜底）。
2. 若选方案一，是否同批把「一个公开头只允许一种模块 API 宏」的检查一起落地——它需要这条偏差先清零，否则树上是红的。
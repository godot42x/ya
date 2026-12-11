# 代码索引

先按职责选模块，再进入模块页或源码目录；只读取当前任务需要的部分。
维护流程见 [code-index skill](../skills/code-index/SKILL.md)。这里只维护代码位置，不记录计划进度或 API 清单。

模块页目前覆盖已核对的 Core、Resource 与文档检查能力；其他模块先提供源码目录入口。未收录的功能仍须搜索源码确认。

## 目录与路径约定

- `Engine/Source/Framework/`：引擎无关可复用能力层（Core / Network / RHI / App / GUI / Render / Resource / Scene / Physics / Physics2D / Audio / Script / ECS / Hierarchy）。**每个子目录是一个 xmake target**，自带 `xmake.lua`。
- `Engine/Source/Applications/`：组装出的应用形态（GameRuntime / GameEditor）。
- 公开头的**唯一物理位置**是模块 `0_include/<Module>/...`（如 `Core/0_include/Core/Base.h`），include 使用公开路径（`Core/Base.h`）。模块根目录只放私有头与 `.cpp`；读任何头都从公开路径进。
- `Engine/Source/Framework/GUI/`：`Runtime/{Widgets,Layout,Binding,Declarative,Compose}` 是独立源码目录，但 `ya-gui-widgets` 一个 target 同时发布 `Widgets/0_include`、`Layout/0_include`、`Binding/0_include`、`Declarative/0_include` 四个 include 根，所以公开路径是 `GUI/Widgets/...`、`GUI/Layout/...` 等。
- `Engine/Shader/`：Slang 源与生成头，`Generated/*` 只读（改生成链，不手改）。
- `Engine/Test/`：GoogleTest（`ya-testing`）；`test/`：零散的单文件 / 链接实验，不参与常规测试。
- `Example/`：示例项目；`Example/GUIWorkbench/` 是 retain-mode GUI demo app。

| 要找的能力 | 源码目录 | 已核对的模块索引 |
| --- | --- | --- |
| 通用值、JSON、反射、资产地址 | [Core](../../Engine/Source/Framework/Core/) | [Core 功能入口](core.md) |
| 资产文档、导入与依赖扫描 | [Resource](../../Engine/Source/Framework/Resource/) | [Resource 功能入口](resource.md) |
| 场景、组件、序列化与运行时 | [Scene](../../Engine/Source/Framework/Scene/)、[ECS](../../Engine/Source/Framework/ECS/)、[Hierarchy](../../Engine/Source/Framework/Hierarchy/) | — |
| 渲染资源、渲染图、2D 与 3D | [Render](../../Engine/Source/Framework/Render/) | [GUI 与 2D 合成入口](gui.md) |
| 图形接口与 Vulkan / GL 后端 | [RHI](../../Engine/Source/Framework/RHI/) | [RHI 功能入口](rhi.md) |
| GUI 控件、布局、绑定与宿主 | [GUI](../../Engine/Source/Framework/GUI/) | [GUI 与 2D 合成入口](gui.md) |
| 应用内核、模块与控制接口 | [App](../../Engine/Source/Framework/App/) | — |
| 连接缝（端点、字节通道、后端能力声明） | [Network](../../Engine/Source/Framework/Network/) | [Network 功能入口](network.md) |
| 物理、音频与脚本 | [Physics](../../Engine/Source/Framework/Physics/)、[Physics2D](../../Engine/Source/Framework/Physics2D/)、[Audio](../../Engine/Source/Framework/Audio/)、[Script](../../Engine/Source/Framework/Script/) | [Audio 功能入口](audio.md)、[Script 功能入口](script.md) |
| 编辑器和游戏运行形态 | [Applications](../../Engine/Source/Applications/) | — |
| 可执行程序与 CLI | [Programs](../../Engine/Programs/) | — |
| Slang 与 shader 生成产物 | [Shader](../../Engine/Shader/) | — |
| 构建、检查和开发工具 | [Script](../../Script/) | [工具功能入口](tooling.md) |
| 测试与调用示例 | [Engine Test](../../Engine/Test/)、[Example](../../Example/) | — |
# 代码索引

先按职责选模块，再进入模块页或源码目录；只读取当前任务需要的部分。
维护流程见 [code-index skill](../skills/code-index/SKILL.md)。这里只维护代码位置，不记录计划进度或 API 清单。

模块页目前覆盖已核对的 Core、Resource 与文档检查能力；其他模块先提供源码目录入口。未收录的功能仍须搜索源码确认。

| 要找的能力 | 源码目录 | 已核对的模块索引 |
| --- | --- | --- |
| 通用值、JSON、反射、资产地址 | [Core](../../Engine/Source/Framework/Core/) | [Core 功能入口](core.md) |
| 资产文档、导入与依赖扫描 | [Resource](../../Engine/Source/Framework/Resource/) | [Resource 功能入口](resource.md) |
| 场景、组件、序列化与运行时 | [Scene](../../Engine/Source/Framework/Scene/)、[ECS](../../Engine/Source/Framework/ECS/)、[Hierarchy](../../Engine/Source/Framework/Hierarchy/) | — |
| 渲染资源、渲染图、2D 与 3D | [Render](../../Engine/Source/Framework/Render/) | — |
| 图形接口与 Vulkan / GL 后端 | [RHI](../../Engine/Source/Framework/RHI/) | — |
| GUI 控件、布局、绑定与宿主 | [GUI](../../Engine/Source/Framework/GUI/) | — |
| 应用内核、模块与控制接口 | [App](../../Engine/Source/Framework/App/) | — |
| 物理、音频与脚本 | [Physics](../../Engine/Source/Framework/Physics/)、[Physics2D](../../Engine/Source/Framework/Physics2D/)、[Audio](../../Engine/Source/Framework/Audio/)、[Script](../../Engine/Source/Framework/Script/) | — |
| 编辑器和游戏运行形态 | [Applications](../../Engine/Source/Applications/) | — |
| 可执行程序与 CLI | [Programs](../../Engine/Programs/) | — |
| Slang 与 shader 生成产物 | [Shader](../../Engine/Shader/) | — |
| 构建、检查和开发工具 | [Script](../../Script/) | [工具功能入口](tooling.md) |
| 测试与调用示例 | [Engine Test](../../Engine/Test/)、[Example](../../Example/) | — |

# Skills Index

按需读取单个 skill，不要全量加载。

## 推荐顺序

`ya-build` > `cross-platform` > `profiling` > `vscode` > `resource-system` > `material-flow` > `render-arch` > `cpp-style` > `code-reorganize` > `debug-review`

若问题描述不清晰，先读 `soul`，澄清后再切到主 skill。

## 索引

- `soul`：需求不清晰、方向未收敛时先做澄清
- `ya-build`：XMake 构建、目标、shader 生成、测试
- `gui-framework`：WidgetTree / 控件 / 布局契约 / Render2D pass slot / GUI host 诊断与 teardown
- `cross-platform`：Windows/MSVC 与 macOS/Clang 跨平台编译规则、DLL 导出、平台差异
- `profiling`：profile 模式、automation trace、低噪音性能冒烟
- `speedscope-analysis`：speedscope trace 抽样转文本、热点定位、交给 AI 分析
- `vscode`：VS Code 任务、调试、clangd、compile_commands
- `resource-system`：AssetManager、resolve、dirty queue、environment lighting、GPU 资源生命周期与保活（RetainedResource / retain vs retire）
- `material-flow`：ECS 到 runtime material 到 render consumer 的数据流
- `scene-object-boundary`：什么该由引擎生成（gizmo / 图标 / 子 mesh）、派生视觉的序列化与可编辑边界、视图可见性 feature 位
- `render-arch`：RenderRuntime、后端边界、render pipeline、shader 生成链
- `cpp-style`：命名、所有权、类布局、热路径风格
- `code-index`：[查找与维护](./code-index/SKILL.md)：开工排查已有能力，新增、移动、改名或删除功能时同步模块索引
- `code-reorganize`：文件拆分、目录重组、include 修复
- `debug-review`：崩溃排查、diff 自检、review 风险
- `subagent-delegation`：派发 subagent（新开 / 续接 / 分叉、模型选择、交接 prompt、并行文件归属、断线恢复、结果核对）

## 维护规则

- 一个任务默认只进入一个主 skill。
- 通用稳定规则继续往 skill 收敛，不要回流到顶层 `AGENTS.md`。
- 已不再是默认路径的内容，不要继续堆在 skill 开头。

## 补充入口

- `2d-gameplay`：[入口](./2d-gameplay/SKILL.md)
- `code-review`：[入口](./code-review/SKILL.md)
- `font-rendering`：[入口](./font-rendering/SKILL.md)
- `game-editor`：[入口](./game-editor/SKILL.md)
- `gui-gallery-design`：[入口](./gui-gallery-design/SKILL.md)
- `localization`：[入口](./localization/SKILL.md)
- `reflection`：[入口](./reflection/SKILL.md)
- `visual-verification`：[入口](./visual-verification/SKILL.md)

## 负责人协作

用户要求组长、主程序或负责人时，先进入 [lead-engineering](./lead-engineering/SKILL.md)，再按收益选择直接处理、临时 subagent 或长期 teammate；派发规则见 [subagent-delegation](./subagent-delegation/SKILL.md)。
- `lead-engineering`：[负责人入口](./lead-engineering/SKILL.md)
- `history-rewrite`：[提交与共享工作区](./history-rewrite/SKILL.md)

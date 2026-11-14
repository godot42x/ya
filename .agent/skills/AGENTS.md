# Skills Index

按需读取单个 skill，不要全量加载。这里**只维护这一份**路由：其他入口只留指针，不重复清单与优先级。

## 索引

- `ya-build`：XMake 构建、目标、shader 生成、测试、worktree 与构建锁
- `cross-platform`：Windows/MSVC 与 macOS/Clang 差异、DLL 导出、平台相关编译链接报错
- `profiling`：profile 模式、automation trace、低噪音性能冒烟
- `speedscope-analysis`：speedscope trace 抽样转文本、热点定位
- `vscode`：VS Code 任务、调试、clangd、compile_commands
- `debug-review`：崩溃排查、日志纪律、diff 自检与 review 风险
- `resource-system`：AssetManager、resolve、dirty queue、环境光照、GPU 资源保活
- `material-flow`：ECS → runtime material → render consumer 的数据流
- `render-arch`：RenderRuntime、后端边界、render pipeline、shader 生成链
- `reflection`：TypeOps / facet / MetaValue、组件 JSON、type_index 不落盘
- `font-rendering`：字体栈、图集、栅格化
- `scene-object-boundary`：生成物边界（gizmo/图标/子 mesh）、派生视觉的序列化与可编辑规则
- `2d-gameplay`：2D 世界线、Tilemap、通行查询、2D 渲染与合批
- `gui-framework`：WidgetTree、控件、布局契约、Render2D pass slot、GUI host 诊断与 teardown
- `gui-gallery-design`：GUI 画廊与视觉规范
- `game-editor`：GameEditor 窗口/工作区/chrome/编辑会话/Inspector/Content Browser/UI Designer
- `localization`：本地化资源与运行时
- `visual-verification`：截图、像素指标与图像验收
- `cpp-style`：命名、类布局、所有权、热路径、开闭/Single Truth/可读性三原则权威定义
- `code-review`：分层与语义归属、三条硬原则的 review 判据
- `code-index`：[查找与维护](./code-index/SKILL.md)：开工排查已有能力，改动同步模块索引
- `code-reorganize`：文件拆分、目录重组、include 修复
- `lead-engineering`：组长/主程序：拆解、派发、review、整合、落地政策
- `subagent-delegation`：派发成员：启动方式、交接 prompt、并行归属、断线恢复、结果核对
- `history-rewrite`：提交、共享工作区索引纪律、历史重写姿势
- `soul`：需求不清晰、方向未收敛时先做澄清

## 维护规则

- 一个任务默认只进入一个主 skill。
- 通用稳定规则继续往 skill 收敛，不要回流到顶层 `AGENTS.md`。
- 已不再是默认路径的内容，不要继续堆在 skill 开头；历史细节下沉到该 skill 的 `references/`。
- 新增或改名 skill 时只改这张清单，不在其他入口补第二份。

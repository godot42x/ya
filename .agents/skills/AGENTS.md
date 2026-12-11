# Skills Index

按需读取单个 skill，不要全量加载。这里**只维护这一份**清单：其他入口只留指针，不重复清单与优先级。

## 索引（按症状选，不按模块名）

左列写“我正在做什么 / 我看到了什么”，右列才是 skill。知道答案的人才会按模块名选；不知道的人只能按症状选。

| 何时进入 | skill |
| --- | --- |
| 构建或链接失败、目标找不到、编译参数不对、shader 生成、测试跑不起来、worktree 与构建锁 | `ya-build` |
| Windows/MSVC 与 macOS/Clang 的差异，DLL 导出，只在某个平台报的编译链接错 | `cross-platform` |
| 要看 profile 数据、automation trace，或做低噪音性能冒烟 | `profiling` |
| 拿到了 speedscope trace，要找热点 | `speedscope-analysis` |
| VS Code 任务/调试配置/clangd/`compile_commands.json` 不对 | `vscode` |
| 崩溃、Vulkan 生命周期问题，要从日志与证据定位 | `debug-review` |
| AssetManager、resolve、dirty queue、环境光照、GPU 资源保活 | `resource-system` |
| ECS → runtime material → render consumer 这条数据流断了 | `material-flow` |
| AppRenderCoordinator、RenderRuntime、后端边界、管线与 shader 生成链 | `render-arch` |
| TypeOps / facet / MetaValue、组件 JSON、`type_index` 不落盘 | `reflection` |
| 字体栈、图集、栅格化 | `font-rendering` |
| gizmo/图标/子 mesh 这类生成物的边界，派生视觉的序列化与可编辑规则 | `scene-object-boundary` |
| 2D 世界线、Tilemap、通行查询、2D 渲染与合批 | `2d-gameplay` |
| WidgetTree、控件、布局契约、Render2D pass slot、GUI host 诊断与 teardown | `gui-framework` |
| GUI 画廊与视觉规范 | `gui-gallery-design` |
| 编辑器窗口/工作区/chrome/编辑会话/Inspector/Content Browser/UI Designer | `game-editor` |
| 本地化资源与运行时 | `localization` |
| 要截图、量像素、做图像验收、判断两张图的差异 | `visual-verification` |
| C++ 命名、排版、所有权、借用失效、热路径建议 | `cpp-style` |
| 要审一段代码：先正确性/失败/生命周期/回归，再看设计和风格 | `code-review` |
| 开工排查已有能力，或改完要同步模块索引 | `code-index` |
| 文件拆分、目录重组、include 修复 | `code-reorganize` |
| 当组长/主程序：拆解、派发、review、整合、落地政策 | `lead-engineering` |
| 被派发做成员：启动、交接 prompt、并行归属、断线恢复、结果核对 | `subagent-delegation` |
| 整理自己未发布的历史、隔离候选、保护共享提交 | `history-rewrite` |
| 需求不清晰、方向还没收敛 | `soul` |

## 维护规则

- 一个任务默认只进入一个主 skill。
- 通用稳定规则往 skill 收敛，不要回流到顶层 `AGENTS.md`；**唯一的例外是跨 ≥2 个 skill 的结论**——必须在根文件给全。单 skill 默认意味着，需要两边上下文才想得起来的规则，一定在其中一个场景被漏掉（判断标准见根文件「会静默错的三件事」）。
- 进入条件写在这张表里，**不要写进 skill 正文**：那时读者已经在里面了，写“什么时候该读我”没有意义。
- 通用稳定规则往 skill 收敛；已不再是默认路径的内容不要堆在 skill 开头，历史细节下沉到该 skill 的 `references/`。
- 新增或改名 skill 时只改这张清单，不在其他入口补第二份；根文件若点名了某个 skill，`docs-index` 会检查它仍然存在。

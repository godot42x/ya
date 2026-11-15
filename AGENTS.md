# AGENTS.md

本文件只提供主入口所需的最小上下文。先读这里，再按需进入 `./.agent/`。不要因为”可能有用”就预读全部 skills / memories。

## 负责人协作与派发

用户要求做组长、主程序或负责人时，按 `./.agent/skills/AGENTS.md` 的角色路由进入。
职责、执行方式选择与项目化参考见 `./.agent/skills/lead-engineering/SKILL.md`；
具体派发、续接、工具映射、并行归属和断线恢复见 `./.agent/skills/subagent-delegation/SKILL.md`。

---

## Project

YA Engine 是 C++20 游戏引擎，渲染后端为 Vulkan 与 GL（`Backend/GL/` 一套代码同时服务桌面 GL 3.3 与 GLES3/WebGL2，平台差异只在入口加载、shader 方言与 capability）；使用 EnTT ECS、ImGui 编辑器、Lua（sol2）和自定义反射系统。

## Main Commands

构建系统只有 XMake；日常工作流优先走 `./ya`。

```bash
./ya cfg
./ya run HelloMaterial
./ya run-editor HelloMaterial
./ya package HelloMaterial
./ya test --target ya --filter Suite.Test
# 自动化：列出/启动/停止引擎实例；**截图与注入输入只走它**，不要用系统 screencapture
./ya control status
./ya control start --editor --project HelloMaterial
./ya control call --project HelloMaterial --method capture_screenshot '{"path":"/tmp/editor.png","target":"viewport","warmup_frames":30}'
```

`capture_screenshot` 是**原生方法**，所以带 `--method`；不带它时 METHOD 会被当成脚本命令包成
`invoke(name=...)`，而原生方法表不在脚本 API 里，结果是"方法不存在"。MCP 的 tools 列表同理只覆盖
脚本命令与 `eval_js`。

需要精细控制时再直接用 XMake：

```bash
xmake l targets
xmake b TargetName
xmake run TargetName
xmake ya-shader
xmake project -k compile_commands
```

更完整的构建、profiling、命令与排障规则，进入 `./.agent/skills/ya-build/SKILL.md`。

> **默认在 worktree 里构建与测试**（见下节）；共享工作区只用于读代码、改文档和必须单点的操作。

## Parallel Agents（worktree 优先）

多 agent 并行的默认形态是**每条工作线一个持久 worktree**：共享工作区只有一个 `build/` 和一份 xmake
配置，别人改到一半的源码会让你的构建直接失败。硬规则如下，细节见
[worktree-first](./.agent/skills/ya-build/references/worktree-first.md)：

```bash
export YA_AGENT_NAME=<你的名字>
uv run --python 3.12 python Script/agent/ya_worktree.py status         # 先看有没有可接手的槽位
uv run --python 3.12 python Script/agent/ya_worktree.py claim <line>   # 接手 idle/stale；没有才 new
uv run --python 3.12 python Script/agent/ya_worktree.py release <line> # 任务结束立刻释放
Script/agent/ya_build.py <target>                                      # 构建只走这里
```

1. **先 `status` 再开工，结束就 `release`**：worktree 是长期资产（每条 5～7 GB），会话中断时最容易漏，收尾补一次。
2. **实体在仓库外**（`../<repo>-wt-<line>`），仓库里 `.worktree/<line>` 只是符号链接：放进仓库会让裸 `xmake` 命中外层工程。
3. **构建一律走 `Script/agent/ya_build.py`**（机器槽位 + 内存感知 `-j`）：多个 worktree 各自裸跑 `xmake b` 会把机器压死——构建树是分开的，内存不是。
4. **只有会结束的命令进锁**：`ya_lock.py run --` 按 checkout 串行、`--kind desktop` 保护桌面、`--kind main` 串行落地；长驻进程（编辑器、`control start`）不进锁。
5. **别人的 worktree 不删**；落地仍串行，一次一个 agent，提交走临时索引（见 `history-rewrite`）。

`new` 会做 bootstrap（插件子模块、共享 Vulkan SDK、对象缓存）；子模块 linked worktree、对象缓存、
`gc`、协调表与 `repair` 见 [worktree-first](./.agent/skills/ya-build/references/worktree-first.md)。

## Working Mode

- 主入口保持克制，只拿完成当前任务所需的最小上下文。
- 问题不明确时先读 `./.agent/skills/soul/SKILL.md` 或者使用 `grill-me`。
- 问题明确后，只进入一个主 skill；必要时再串行切换下一个。
- 遇到历史回归、已知坑、相似故障时，才额外读取 `./.agent/memories/*.md`。

完整索引见 `./.agent/AGENTS.md`；路由与 skill 清单见 `./.agent/skills/AGENTS.md`。

## Skill Routing

**路由的唯一真源是 `./.agent/skills/AGENTS.md`**（含优先级与完整 skill 索引）。
这里不重复列表，避免多处漂移。

几个最常走的入口：

- 构建、目标、编译、shader 生成、测试：`./.agent/skills/ya-build/SKILL.md`
- GUI 框架（WidgetTree/控件/布局契约/Render2D pass slot/GUI host 诊断与 teardown）：`./.agent/skills/gui-framework/SKILL.md`
- GameEditor（窗口/工作区/chrome/编辑会话/Inspector/Content Browser/UI Designer）：`./.agent/skills/game-editor/SKILL.md`
- 跨平台（Windows/MSVC 与 macOS/Clang 切换、DLL 导出、平台差异编译/链接报错）：`./.agent/skills/cross-platform/SKILL.md`
- 资源加载、resolve、dirty queue、environment lighting：`./.agent/skills/resource-system/SKILL.md`
- 崩溃排查、review、自检、日志纪律（tick 里禁止刷屏日志）：`./.agent/skills/debug-review/SKILL.md`
- 反射（TypeOps / facet / MetaValue、type_index 不落盘、组件 JSON）：`./.agent/skills/reflection/SKILL.md`

其余 skill 见 `./.agent/skills/AGENTS.md`。

## Core Rules

- **开工前先排查重复实现**：先查代码索引并搜索相关源码、公共类型和调用入口，确认项目是否已有同类能力。已有实现不足时，优先扩展或重构其所属公共层，不能因为没找到入口就另造一套。
- **及时维护代码索引**：统一入口为 [代码索引](./.agent/code-index/README.md)，查找与维护按 [code-index skill](./.agent/skills/code-index/SKILL.md) 执行。新增、迁移、重命名或删除功能时，同步更新所属模块页；索引未收录仍须搜索源码核实。
- **架构设计与实现优先检查开闭原则**：明确扩展维度，让新增能力通过现有扩展点接入；扩展点不足时完善其设计，避免在通用流程中不断增加具体类型分支。

- 禁止做 "目前能用就行" 的修复以及重构，应该以架构师的视角来思考问题。避免在补丁之上打补丁，hack之上补hack。遇到目前架构不合理，不支持的时候，及时重构，不断重构是项目良好迭代的关键。

- **架构设计与实现必须保持 Single-Truth（单一事实源）**：同一事实和规则只有一个权威来源，其余位置引用或派生，避免重复存储、重复定义和需要手工同步的平行实现。例如：
  Shader生成文件只读；修生成链，不手改 `Generated/*`。 Shader-facing C++ 类型以 Slang 生成头为单一事实源（Slang 是唯一 shader 语言，GLSL/shaderc 路径已退役）；不要手写 UBO / SSBO / push constant / indirect command 镜像结构。

- 考虑资源的生命周期，例如:
   渲染管线不在帧录制中途重建 GPU 资源；延迟到安全时机, 命令录制期引用到的 GPU 资源、image view、descriptor 数据必须至少活到 queue submit 完成。

- 3D 采用右手系(X-right, Y-up, Z-backward), 2D 采用左上角为原点(X-right, Y-down)
- 日志优先使用项目的日志库 `YA_CORE_TRACE/DEBUG/INFO/WARN/ERROR/ASSERT`。
- 代码风格倾向**成员变量在函数声明之前**(data-orient-programming, 关注类持有什么数据，而不是提供什么方法)
- 执行plan的时候，分批次分类聚合提交代码，plan  的改动和实际改动进入同一个commit
- 禁止以完成任务为目标而进行任何作弊, 如制造提交数量但没有任何实质的改动，遇到卡点及时提出, 每个 checkpoint 必须对应用户明确要求的单一可验收目标，不能把无关修复、占位实现、重复拆分或仅改文档伪装成推进。
- 计划执行必须先复述当前目标和边界，再实施；每个 checkpoint 说明保留/未完成/偏离项。不得为了满足“继续”而臆造新任务。

- plan files 相关先读 `./.agent/plan/AGENTS.md`
- 多 agent 并行默认用持久 worktree（`uv run --python 3.12 python Script/agent/ya_worktree.py new <line>`，实体在仓库外）。锁分两种：`ya_lock.py run --` 是**按 checkout** 的构建锁（worktree 之间不再互相排队，只有共用同一 checkout 时才串行）；窗口化测试用 `ya_lock.py --kind desktop run --`，它保护全局桌面。见「Parallel Agents」。
- 新增或改写的 agent 脚本优先用 Python（跨平台、无 bash 依赖）；shell 只保留薄包装或既有脚本。

- (目前) **没有 release，资产不做向前兼容**：本仓库没有对外发布版本，场景/资产/组件字段的旧格式不需要读、不需要迁移工具、不需要 legacy 别名。改格式时一次改干净（字段删掉、内容就地改、旧路径不留分支）——比「读旧写新」的两份真相更可维护。
- **Python 环境一律用 `uv`**：`uv run` 跑脚本、`uv python install <版>` 装解释器、`uv pip` 装包；不要依赖系统 `python3`（本机是 Xcode 的 3.9.6，`emsdk` 这类工具直接拒绝运行），也不要用"碰巧在 PATH 上"的解释器。拿路径用 `$(uv python find 3.12)`。

## Repo Facts

源码布局、公开头路径规则、GUI 的四个 include 根、后端目录、测试与示例位置，见
[code-index/README.md](./.agent/code-index/README.md) 的「目录与路径约定」；模块 → 目录对照表也在那一页。

## Documentation Policy

- 设计契约（职责、依赖、状态权威、跨模块协议）只写在 [architect](./.agent/architect/README.md)，按条款编号引用；规则正文与状态变更需用户批准
- 稳定架构、长期工作流、可复用规则写到 `./.agent/skills/`
- 历史故障、回归根因、项目坑点写到 `./.agent/memories/`
- 阶段性重构目标与进度写到 `./.agent/plan/`；该目录是阶段性工件，不默认代表当前主工作流
- 顶层 `AGENTS.md` 只保留当前默认路径；兼容路径只做简短说明

分层（渐进式披露），写和读都按这四层：

| 层 | 位置 | 放什么 |
| --- | --- | --- |
| L1 入口 | 根 `AGENTS.md` | 只做路由，不放规则细节 |
| L2 索引 | `.agent/skills/AGENTS.md`、`.agent/memories/AGENTS.md` | 路由与索引，唯一真源 |
| L3 契约 | `<skill>/SKILL.md` | 稳定规则、责任边界、intent |
| L4 细节 | `<skill>/references/*.md` | 展开的实现细节、分场景补充 |

- **路由只在 L2 维护**：其他入口只留指针，不重复优先级或清单。
- **体量预算**：L3 与 L4 单文件各不超过 300 行；超了下沉到 `references/`。
- **引用纪律**：只写符号名与路径，不写行号；相对链接必须能从本文件所在目录解析。
- **符号/签名不进 prose**：API 清单属于生成物，手写必腐。
- 改动后用 `uv run --python 3.12 python -m ya_tools.checks.ya_agent_docs_lint` 自检（已接入 `./ya ci`）。

## Git

### 提交格式

- 标题一行：`[module] 做了什么`，祈使句，不超过 72 列；不写 "update/refactor/fix stuff" 这类空词。
- 标题下空一行再写正文：先说**为什么**（原来的问题、为什么是这个改法），不要复述 diff。
- 事情不止一件时分小标题或列表，**一行一句话**，别把三个判断塞进一句长句。
- 门禁要读的 trailer 写进消息（`Docs-only:`、`Verified:`），见提交门禁。

```
[vulkan] fix swapchain resize

```

```
[assets] scan declared references into edges

References used to be guessed from the JSON shape, which missed half of them and
invented the other half.

- the registry stays the identity authority
- the scan only writes the index
```

### 干净历史

- 对于重复修改某个bug，中间的折腾不应该进历史，保留正确的修复内容
- 用户让改正错误实现时, 优先考虑 **撤销自己的不正确改动要重写历史，不要追加 revert 提交**：
- 把自己刚提交的改动回退掉时，用 `git reset --soft <目标>` 把该提交从历史中抹去, 只保留最终状态，然后重新提交最终结果；
- 追加一个 revert 提交会把「错误做法 + 撤销动作」两笔都留在历史里，属于污染历史；
- 只有针对已推送到远端、或不属于自己的提交，才使用 `git revert`。

### 提交、合并前

**前提（多 agent 共享工作区时必查）**：`git reset` / `--amend` / `rebase` 动的是**共享分支的
HEAD**。动手前 `git rev-parse HEAD` 必须仍是你自己刚形成的那笔、且上面没有别人叠的提交；
hash 变了就停，改成新提交。否则你摘掉 / 改写的是别人的提交，别人的工作会从分支上消失。

### 共享工作区禁区

多个 agent 共用同一工作区时，**索引和工作区都是共用资源**：不用裸 `git commit`、不用
`git add -A`，不用 `git reset --hard` / `git clean -fd` / `git stash`，不用
`git checkout -- .` / `git restore .`。提交走临时索引并按显式路径 add，提交后立刻
`git read-tree HEAD` 同步真实索引（否则下一次裸 `git commit` 会把整条线退回）。

完整命令、混着别人 hunk 的文件怎么提交、索引"假的待提交"的判据见
`.agent/skills/history-rewrite/references/shared-workspace.md`；派发时的提交归属见
`.agent/skills/subagent-delegation/SKILL.md`。
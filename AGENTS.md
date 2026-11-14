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

多 agent 并行的默认形态是**每条工作线一个持久 worktree**，而不是共用一个工作区抢锁。
共享工作区只有一个 `build/` 和一份 xmake 配置：别人改到一半的源码会让你的构建直接失败
（实测过一次：对方改 `Limits.slang` 未同步生成头，整条线的全量回归停摆二十分钟）。

```bash
export YA_AGENT_NAME=<你的名字>
uv run --python 3.12 python Script/agent/ya_worktree.py status              # 先看有没有可接手的槽位
uv run --python 3.12 python Script/agent/ya_worktree.py claim <line>        # 接手 idle/stale 槽位（--force 仅用于对方已消失）
uv run --python 3.12 python Script/agent/ya_worktree.py new <line>          # 没有可复用的才建（含 bootstrap）
uv run --python 3.12 python Script/agent/ya_worktree.py release <line>      # 任务结束立刻释放
```

- **先 `status` 再开工，结束就 `release`**：worktree 是长期资产不是一次性的，
  每条常驻 5～7 GB。同线有 `idle`/`stale` 槽位就 `claim`，不要起新名字再开一条
  （`new` 遇到已有槽位会提示改走 `claim`）。会话被中断时这条最容易漏，收尾补一次。

- 实体在 `../<repo>-wt-<line>`，仓库内 `.worktree/<line>` 只是符号链接视图；
  **不要把 worktree 实体放进仓库**：裸 `xmake` 会向上命中外层工程并构建错误的目标。

- `new` 会做 bootstrap（插件子模块、共享 Vulkan SDK 链接、共享对象缓存）。缺任一步，
  配置会报 `unknown target(utility.cc)` 或 `packages(vulkansdk) not found`。

- 缓存是 **xmake 自带对象缓存**（`build.ccache`，默认已开），不是 PATH 上的 ccache；
  共享目录固定在仓库内 `build_cache/`（不再往 `~` 里堆），`cache-clean` 删除、
  `cache-migrate` 可把旧的 `build/.build_cache` 搬过来复用。

- 子模块（`Engine/Plugins/{log.cc,utility.cc}`、`Engine/ThirdParty/{LearnOpenGL,Vulkan-Samples-Assets}`）
  在 worktree 里是**子模块仓库的 linked worktree**：
  `git -C <主checkout>/<path> worktree add --detach <worktree>/<path> <gitlink>`。对象来自主 checkout 的
  `.git/modules/<path>`（不下载、不复制），目录里的 `.git` 是 git 自己写的指针（绝对路径、指向
  `.../modules/<path>/worktrees/<name>`），所以 `status` / `submodule status` / `rebase` / `switch`
  都跟 git 一致，内容停在哪个 commit 由 index 的 gitlink 决定。旧 worktree 用
  `uv run --python 3.12 python Script/agent/ya_worktree.py repair --path <路径>` 就地换成 worktree（旧的拷贝会被替换）。
  磁盘代价是真实检出（四个合计约 1.3 GB/槽位）：用户明确接受这个取舍——宁可占盘，也不要漂移。

- **构建一律走 `Script/agent/ya_build.py`**（机器级槽位默认 2 + 按空闲内存选 `-j`）。三个 worktree 各自裸跑 `xmake b` 会把机器压死：构建树是分开的，内存不是。

```bash
Script/agent/ya_build.py ya-render-3d-test        # 排队 + 内存感知 -j + --linkjobs=1
Script/agent/ya_lock.py --kind machine status    # 槽位被谁占着
```

- 同一 checkout 内的构建/测试串行仍可用 `Script/agent/ya_lock.py run -- …`（per-checkout 锁，worktree 之间不互相排队）；窗口化测试独占桌面用 `--kind desktop`。
- 只把「自己会结束」的命令放进锁；长驻进程（编辑器、`control start`）不要进锁。
- 落 main 仍串行：一次一个 agent 提交/合并，落完在 main 跑快速组再继续；提交走临时索引。
- 跨对话共享（本机协调表，不入库、没有就跳过）：开工前 `uv run --python 3.12 python Script/agent/ya_worktree.py coord` 读取，表的位置见 worktree-first 的共享资产清单；
  落 main 前拿全局锁 `uv run --python 3.12 python Script/agent/ya_lock.py --kind main run -- ...`（详见派发与 worktree-first）。
- 换构建模式（`xmake f -m profile`、`--ya_profile=gui`）本来就只能在独立 worktree 做。
- 槽位心跳过期即 `stale`：用 `claim --force` 接手并记账。**别人的 worktree 不删**，
  除非三项都成立【分支已合入 main + 槽位 `idle`/`stale` + 原 agent 已不在场】；
  满足的用 `gc` 先看清单，确认后 `gc --apply`（或单个 `rm <name>`）。

细节见 `./.agent/skills/ya-build/references/worktree-first.md`；共享工作区锁的细节见
`./.agent/skills/ya-build/references/profiling-and-locks.md`；派发归属见
`./.agent/skills/subagent-delegation/SKILL.md`。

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

- `Engine/Source/Framework/`：引擎无关可复用能力层（Core / RHI / App / GUI /
  Render / Resource / Scene / Physics / ECS / Hierarchy）。每个子目录是一个
  xmake target，自带 `xmake.lua`。
- `Engine/Source/Applications/`：组装出的应用形态（GameRuntime / GameEditor）。
- `Engine/Source/<tier>/<Module>/include/<Module>/...`：该模块公开头的唯一
  物理位置，公开路径即相对 `include/` 的路径（如 `Core/Base.h`）。模块根目录
  只放私有头与 `.cpp`；读任何头都从公开路径进。
- `Engine/Source/Framework/GUI/`：GUI 框架。`Runtime/{Widgets,Layout,Binding,Declarative,Compose}`
  是独立源码目录，但 `ya-gui-widgets` 一个 target 同时发布
  `Widgets/include`、`Layout/include`、`Binding/include`、`Declarative/include`
  四个 include 根，所以公开路径是 `GUI/Widgets/...`、`GUI/Layout/...` 等。
- `Engine/Source/Framework/RHI/Backend/Vulkan/` 与 `Backend/GL/`：两个参与编译的后端。GL 只有一个后端
  与一个 target（`ya-rhi-gl`），桌面 GL 3.3 和 GLES3/WebGL2 共用同一份源码，平台差异由三处隔离吸收：
  `GL/GLProc` 负责入口加载（桌面 glad、Emscripten 无需加载）、shader 方言在**生成期**决定、能力差异由
  `--ya_capability` 表达。没有 `Backend/OpenGL/` 这个目录。
- `Engine/Shader/`：Slang 源与生成头（`Generated/*` 只读）。
- `Engine/Programs/`：可执行入口（YARuntime / ShaderCompiler / ya-cli）。
- `Engine/Test/`：GoogleTest（`ya-testing`）；`test/`：零散的单文件 / 链接实验。
- `Example/`：示例项目；`Example/GUIWorkbench/` 是 retain-mode GUI demo app。

## Documentation Policy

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

消息内容: 需要足够精炼，不要废话连篇，说出精髓和代码一一映证即可。
例如：`[vulkan] fix swapchain resize`、`[material/phong] add specular`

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

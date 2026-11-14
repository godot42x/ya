---
name: subagent-delegation
description: 派发 subagent 的规则：新开 / 续接（resume）/ 分叉（self）怎么选、模型怎么选、交接 prompt 写什么、与父 agent 并行时的文件归属、断线恢复与结果核对。当需要用 Task 工具委派任务、续接已有 subagent、或 subagent 中断 / 结果待核对时使用。
---

## 三种启动方式

| 方式 | 做法 | 上下文 | 适用 |
| --- | --- | --- | --- |
| 新开 | `subagent` | 空白，只看得到 prompt | 换了一块代码、旧上下文里有被推翻的方案 |
| 分叉 | `subagent_fork` | 继承父会话已完成的回合 | 背景难转述、子任务就建立在本对话之上 |
| 续接 | 对已有成员 `send_message` | 保留它读过的文件与判断 | 同一块代码上的返工、补一处、收尾 |

续接规则：
- 运行中的成员在下一步处理消息；空闲成员被唤醒后开始新回合。
- 同一工作线优先续接已结束的成员，不要每次新开：省预热，也避免两个成员改同一块。
- 换模型只改路由不改身份：`switch_agent_model` 改道即可，续接时不要为了换模型新开一个。
- 成员完成会以新回合自动投递结果，不要 `wait_agent` 阻塞等它，也不要对同一笔重复催问。

## 按线复用（subagent 池）

| 线 | 典型范围 |
| --- | --- |
| Editor | `Applications/GameEditor`、设计器、面板、调试页 |
| 渲染 | RHI、render graph、2D/精灵 pass、相机投影与提取、字体资源（图集、栅格化） |
| GUI 底层 | WidgetTree、布局、文本栅格、compose |
| Gameplay | 脚本绑定、Lua、场景生命周期、Game UI host、示例项目 |

跨线任务（字体缓存碰渲染资源 + GUI + 编辑器调试页）归给改过其主体的那个 agent。

续接时：
- prompt 开头先让它跑 `git log <它上次看到的提交>..HEAD --stat` 和 `git status`：别人（用户、其他 agent）改过的文件，它记忆里的内容已过期，要重新读。
- 本轮的决策、禁区、验证基线仍要写全，不要假设它还记得。
- 池子里同一条线同时只有一个任务在跑；有构建的任务本来就串行（一个仓库一份 xmake 构建）。

换新的而不是续接：
- 同一个 agent 已连续做过 4～5 个任务，或上下文明显很长；
- 它的方案被推翻过，旧结论会干扰；
- 要换模型；
- 成员不可用（`corrupt`/`unsupported`/`unavailable`）或上下文已失效，按「断线恢复」交接后新开。

表只在当前会话有效，agent id 不会跨会话保留。

## 模型与路由

- 子 agent 的 provider/model 由会话 allowlist 决定：派发时不传 `provider`/`model`，传了也只按 allowlist 校验。
- 要换模型：对**已存在**的成员用 `switch_agent_model` 改道，下一次 step 生效，不重建、不丢上下文；只有它的直接上级能改它。
- 端点耗尽（额度、密钥、代理、持续 4xx/5xx）时不要放弃该成员，也不要另起一个重做：先改道，再 `send_message` 让它从断点继续。
- Cursor 时代的 model fast 变体、`.cursor/agents/` 硬规则、`run_in_background` 等取证已不属于当前 harness，见 [references/cursor-era-notes.md](references/cursor-era-notes.md)。


## 并行派发

- 能并行的前提：各 worker 的**文件范围互不重叠**（含生成物和共用的场景 / 资产文件）；有重叠的事项合并给同一个 worker 按顺序做，或串行。
- 共用一个构建目录，构建 / 测试 / 运行同一时间只能一份：prompt 里要求 worker 把这些命令包进
  `Script/agent/ya_lock.py run -- <命令>`，先 `export YA_AGENT_NAME=<任务名>`，用 `Script/agent/ya_lock.py --kind machine status`
  看谁占着（规则见 `ya-build` skill「并行 agent 的独占构建锁」）。长驻进程不放进锁。
- 提交仍由父 agent 做：要求每个 worker 报告按「一个可验收目标一个提交」分好的文件清单，父 agent 按路径分别暂存。
- 同一时刻只允许一个 worker 在共享工作区提交。并行要提交时要么串行，要么各用独立 worktree。
- 并行 worker 同时改同一类共享文件（如示例场景）是冲突来源，派发前先拆开顺序。

## 新开时的交接 prompt

subagent 看不到用户消息和父 agent 的历史，prompt 要自足：

1. **仓库与必读**：仓库路径；先读根 `AGENTS.md`，再列出本任务相关的 skill / plan 文件。
2. **背景**：相关提交 hash（让它自己 `git show`）、当前状态、上一个 agent 留下的未提交改动和产物路径。
3. **已定方案**：用户已拍板的决策原样写进去，不要让它重新选。
4. **步骤**：按顺序列出，每步写清验收标准。
5. **验证**：构建、过滤测试、全量测试（上次的通过数作为对照）、`rg` 删除检查。
6. **提交**：一个可验收目标一个提交；只 `git add` 本任务文件；提交前 `git diff --cached --stat` 自检。
7. **禁区**：用户自己的未提交改动逐个列出（路径），以及父 agent 正在并行改的文件。
8. **停止条件**：做不成或发现方案本身有问题就停下来如实报告，不硬做、不拿别的结果凑数。
9. **回报内容**：提交 hash 与文件清单、测试结果、关键数字、偏离项与未完成项。

## 与父 agent 并行

- 开工前按文件划分归属：subagent 改哪些、父 agent 改哪些，写进 prompt。
- 有交叉的路径（比如 subagent 要归档目录，父 agent 的文档引用该目录）：让 subagent 只报告受影响的引用，父 agent 等它完成后统一修，再提交。
- 父 agent 自己的改动在 subagent 完成前不提交，避免和它的提交交错。
- 同一工作区共用一个暂存区：subagent 运行期间父 agent 不要 `git add` / `git mv`（`git mv` 会直接暂存重命名），
  否则会被 subagent 的下一次 `git commit` 带走。需要移动文件时先 `git mv`，再 `git reset -q -- <路径>` 撤出暂存区，提交时再暂存。
- 同一仓库同时只跑一份 xmake 构建；多个要构建的任务交给一个 subagent 顺序做，或者放到独立 worktree。

## 断线恢复

subagent 报 `Connection failed repeatedly` 等错误结束时：
1. `git log` / `git status` / `git worktree list`：哪些已提交、哪些改动留在工作区、有没有遗留 worktree。
2. 读 transcript 末尾：停在哪一步、产物（截图、日志）放在哪。
3. 先尝试续接；失败就新开，把第 1、2 步查到的状态写进交接 prompt（已完成 / 已改未提交 / 已有产物 / 已知问题）。
4. 区分工作区里哪些是它留下的、哪些是用户自己的，后者写进禁区。

## 结果核对

subagent 的结论不直接转述给用户，先核对：
- `git show --stat <hash>`：文件范围是否符合任务，用户的改动是否仍未提交、原样留在工作区。
- 产物亲自看：截图用 Read 打开，数字和日志对得上。
- 删除类目标用 `rg` 复查。
- 实现质量：测试能过不等于干净。看 diff 有没有为 debug 需求加 release 状态、靠约定维持的不变量、每帧分配 / 排序、同一规则复制多份。

## 沙箱与实例

- `ps`、全量测试、编辑器/runtime 截图通常需要更宽的执行环境；构建与测试仍走 `Script/agent/ya_build.py`。
- 跑编辑器前确认没有残留进程，否则会撞实例锁（`already running as pid`）。
- 跨提交对比用 `git worktree add /tmp/<name> <hash>`，结束后 `git worktree remove`。

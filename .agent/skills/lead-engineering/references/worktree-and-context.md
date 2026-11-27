# Worktree 与热上下文（调度层）

机制细节在 `../../ya-build/references/worktree-first.md`（布局 / 命令 / 对象缓存 / 回收纪律）与
`../../subagent-delegation/SKILL.md`（三种启动方式 / 缓存与模型回落 / 断线恢复）。
这里只写 **Lead 怎么排**。

## 一条车道 = 一个成员 = 一个持久 worktree

- 车道（line）是调度单位：渲染、场景/序列化、资源、GUI。一条车道长期只由一个成员拥有。
- worktree 是车道的物理载体：实体在 `../<repo>-wt-<line>`，仓库内只有 `.worktree/<line>` 符号链接视图。
- 换成员不是换 worktree：新成员接手同一车道时**沿用同一个 worktree**，热构建与对象缓存都还在。

```bash
uv run --python 3.12 python Script/agent/ya_worktree.py status            # 先看 idle/stale 槽位
uv run --python 3.12 python Script/agent/ya_worktree.py claim <line>     # 接手空闲槽位（不要 new）
uv run --python 3.12 python Script/agent/ya_worktree.py release <line>   # 车道结束立刻释放
```

判据：**能 claim 就不要 new**。`new` 只用于确实没有可复用槽位的新车道；每次 new 都要付一次 bootstrap 与冷构建。

## 热上下文复用（本模式的主要收益）

同一个成员跨 checkpoint 保留，收益有三层：

1. **对话上下文**：它已经知道这条车道的约束、验收格式、踩过的坑；
2. **prompt 前缀缓存**：同一成员、同一模型的连续 turn 能命中缓存（`subagent-delegation` 的"缓存与模型回落"）；
3. **构建热缓存**：同一 worktree 的 `build/`（含它的 `.build_cache`）不重建；缓存不跨 worktree 共享。

### 复用时的 brief 写法

- **增量而非重述**：只写这一个 checkpoint 的新增目标、边界变化、验收；不要再贴一遍项目背景（它记得）。
- 指路径让它自己读：`plan.md` / `progress.md` / 相关 skill，而不是把内容粘进 prompt。
- 明确"接着上一笔"：告诉它基线 commit 与自己上一笔的 hash。

### 什么时候必须换 fresh

| 信号 | 处置 |
| --- | --- |
| 开始忘约束（重复犯已纠正的错） | 收窄任务；仍不行就换 fresh 成员接手同一 worktree |
| 汇报开始脱离 brief（自选目标） | 同上，并在 progress 里记下"为什么换人" |
| 上下文长到影响判断（注意力稀释） | 换 fresh；brief 自包含 + 一句"前情见 progress.md" |
| 跨车道新活 | 新成员、新 worktree（不要塞进旧成员） |

**不要**把一个成员在两条车道之间来回切：前缀缓存与上下文都会被污染。

## 每次派发前的 worktree 检查

| 检查 | 命令 | 失败时的处理 |
| --- | --- | --- |
| 分支落后 main | `git -C <wt> rev-list --left-right --count HEAD...main` | 右侧计数表示 main 独有提交；保护在飞改动，按历史归属选择同步方式 |
| 有未提交改动 | `git -C <wt> status --short` | 不要 rebase，先让成员提交或说明 |
| 子模块 HEAD 与 gitlink 不符 | `ya_worktree.py status` 或 git 状态 | `ya_worktree.py repair --path <wt>` |
| 构建配置缺 importer | `xmake show -l targets \| grep ya-resource-import` | dev 形态需要 `--ya_import=on`（agent worktree 的 bootstrap 默认带） |
| 磁盘/内存吃紧 | 看 `build/` 体量、`top` | 降并发；`ya-testing` 全量构建可能到 1 小时以上 |

## 构建与并发

- **在 worktree 里构建**；共享工作区只读代码、改文档、做必须单点的操作。
- 并发按构建服务预算、内存和 Lead 审阅带宽选择，不把历史机器上的车道数当固定上限。
- 构建统一由 `./ya` 或同服务的 `Script/agent/ya_build.py` 分配机器槽位和并行度，各 worktree 保持独立配置。
- 截图/视觉验证记录夹具、分辨率、warmup 和环境；历史帧数只作为对应夹具的测量，不通用于所有场景。

## 交接与回收

- 成员结束一个 checkpoint：commit → 报 hash → **不 merge** → 释放槽位（`release`）或保持占用等下一个 checkpoint（同车道连续推进时保持占用更省）。
- 有明确下一 checkpoint 时可继续持有；没有在飞工作则 release。release 只释放归属，不删除目录，热构建仍保留，磁盘回收另按 gc 规则执行。
- 别人的 worktree 不删。`gc` 只在三项同时成立时用：分支已合入 main + 槽位 idle/stale + 原 agent 已不在场。

## 与 breakage 的关系

热上下文不是免检理由：每个 checkpoint 仍按 `lead-engineering` 的审阅流程核对目标、实际行为、相关契约与适当证据，
热缓存只降低**成本**，不降低**验收标准**。
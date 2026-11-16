# Worktree 优先（持久 worktree + 槽位 + 共享对象缓存）

共享工作区 + 全局锁能保证“不同时构建”，但挡不住“别人的半成品让你编译不过”。
持久 worktree 把每条工作线隔离，同时保留各自的增量构建目录。

## 布局

```text
../<repo>-wt-<name>     真正的 git worktree，build/ 在这里（不要放进仓库！）
.worktree/<name>        指向它的符号链接，方便 IDE 查看/预览
.worktree/<name>.slot   分支、主人、心跳、state（不提交）
```

`/.worktree/` 写进 `.git/info/exclude`（本地排除），`new` 会自动补。

**为什么必须在仓库外**：裸 `xmake` 会向上查找工程根。worktree 放在仓库内时，
它会命中外层 `xmake.lua` 并构建外层树（实测打印 "You are working in the project
directory(<外层>)"，0.18s 假成功、没有编译任何文件）。`./ya` 自身定位无此问题，
但裸 `xmake` 有；所以实体放外面，视图用符号链接。

### 子模块：真实目录，而且是 linked worktree

`Engine/ThirdParty/LearnOpenGL`、`Vulkan-Samples-Assets` 与 `Engine/Plugins/{log.cc,utility.cc}`
在 index 里是 **gitlink（mode 160000）**。git 要求该路径是真实目录，指向目录的软链接会让
**每一次 index 写入**失败：

```text
fatal: expected submodule path 'Engine/ThirdParty/LearnOpenGL' not to be a symbolic link
```

后果是 `git add` / `checkout` / `reset` / `status` 全部报错，而错误信息离真正原因很远，
看起来像无关故障。

当前做法**不是拷贝，而是子模块仓库的一个 linked worktree**：

```bash
git -C <主checkout>/<path> worktree add --detach <worktree>/<path> <gitlink>
```

对象直接来自主 checkout 的 `.git/modules/<path>`（零下载、零复制），目录里的 `.git` 由 git
自己写（绝对路径、指向 `.../modules/<path>/worktrees/<name>`），所以 `status`、`submodule
status`、`rebase`、`switch` 都与 git 认知一致，内容停在 index 的 gitlink 上。代价是真实检出：
四个子模块约 **1.3 GB/槽位**，用户已明确接受（宁可占盘，也不要内容漂移）。

拷贝方案（APFS clone + 删 `.git` 指针）已删除：它把「内容对不对」变成第二个事实源，
拷贝带着主 checkout 的相对 gitdir 会让 worktree 里的 git 命令直接 fatal。

旧 worktree 里还是拷贝（或软链接）的，用下面这条就地换成 worktree：

```bash
uv run --python 3.12 python Script/agent/ya_worktree.py repair --path <worktree 路径>
```

## 命令

```bash
uv run --python 3.12 python Script/agent/ya_worktree.py new <name> [--base main] [--no-cache] [--cache-dir DIR]
uv run --python 3.12 python Script/agent/ya_worktree.py status | list
uv run --python 3.12 python Script/agent/ya_worktree.py claim <name> [--force] | release <name> | heartbeat <name>
uv run --python 3.12 python Script/agent/ya_worktree.py enter <name> | sync <name> | prune <name> | rm <name> [--force]
uv run --python 3.12 python Script/agent/ya_worktree.py gc [--apply]        # 回收：已合入 main 且无人持有的槽位
uv run --python 3.12 python Script/agent/ya_worktree.py cache-clean | cache-migrate
```

`new` 自动完成 bootstrap：把四个子模块做成 linked worktree（见上），
`status` 的每行槽位下面会出现三类子模块诊断（都指向 `repair`）：

| 输出 | 含义 |
| --- | --- |
| `submodule <name>: HEAD 1234abcd != gitlink 5678ef90 (run repair)` | 检出被移走了；`repair` 会 checkout 回 gitlink |
| `submodule <name>: empty (run repair)` / `copied directory, not a git worktree` | 旧方案残留或没物化 |
| `orphan submodule worktree: <name>: <path>` | 模块库里注册着已经不存在的目录；`rm`/`repair` 会清 |
调用 `Script/ya_tools/environment/setup_vulkan_sdk_macos.py` 链接主工程的共享 Vulkan SDK，并把对象缓存指到
仓库内的 `build_cache/`（不往 `~` 里堆；`cache-clean` 删除，`cache-migrate` 把旧的
`build/.build_cache` 搬过来复用）。跳过任何一步都会配置失败：缺子模块报
`unknown target(utility.cc)`，缺 SDK 链接报 `packages(vulkansdk) not found`。

## 对象缓存的边界

`build.ccache` 是 XMake 的对象缓存，不等于 PATH 上的 ccache 程序。受管 worktree 可统一使用主 checkout 的 `build_cache/`；实际配置以 helper 输出与 XMake 配置为准。

同 checkout 增量构建的收益最确定。跨 worktree 命中受绝对路径、编译参数、预处理内容、unity 源和工具链影响，不能仅凭共享缓存目录推定路径无关或一定命中。
历史微基准曾观察到跨目录收益，真实工程后续也观察到绝对路径导致重编；这些是不同实验条件，不构成通用性能保证。当前推荐复用持久 worktree，并在当前机器测量命中与成本。

## 活性与脏槽位

- `state=busy` 且心跳在 TTL（`YA_SLOT_TTL_SECONDS`，默认 7200 = 2 小时）内 = `live`；
- 显式 `release` = `idle`，谁都能接手；
- 心跳过期 = `stale`：不自动删 worktree，只标记可回收；下一个 agent 用
  `claim --force` 接手，note 记录原主人；
- pid 只是提示：agent 不是一个长驻进程，按 pid 判活会立刻误判；
- 任何 helper 调用都会刷新心跳，长任务中途建议显式 `heartbeat`。

TTL 偏长会让槽位一直显示 `live`，别人不敢接手；要更快转为 `stale` 就调小
`YA_SLOT_TTL_SECONDS`（按秒）。

## 回收纪律（worktree 不是一次性的）

每条 worktree 常驻 5～7 GB（含自己的 `build/`），开完不收会一直堆在磁盘上。闭环三步：

1. **复用**：线名取自长期主题或 subagent 池（Editor / 渲染 / GUI 底层 / Gameplay），
   不是任务标题。开工前先 `status`，同线有 `idle`/`stale` 槽位就 `claim`，不要 `new`
   ——`new` 遇到已有槽位会提示改走 `claim`。同一条线的后续任务继续复用同一个槽位。
2. **释放**：任务结束（提交完、或落 main 之后）立刻 `release`，让槽位回到 `idle`
   可被接手。会话被中断时这条最容易漏，收尾补一次。
3. **回收**：分支已合入 main、无人持有且确需释放磁盘的槽位才考虑回收；近期仍会复用的保留热构建。`gc` 列出候选
   （默认只列不改，输出 `RECLAIM=yes` 的槽位），确认后 `gc --apply`；删单个用
   `rm <name>`。判定条件三选全中才算安全：分支已合入 main + 槽位 `idle`/`stale`
   + 原 agent 已不在场；别人的槽位不满足就不动。

`rm` / `gc --apply` 会拒绝有未提交改动的 worktree（提示后跳过，不丢东西）；
共享的 `build_cache/` 不受影响，要清它用 `cache-clean`。

## 边界

- 落 main 仍串行：一次一个 agent 合并，落完在 main 跑快速组再继续。
- 生成的 shader 头不手并：合并后重新生成再提交。
- 窗口化/指针测试仍独占桌面：同时只跑一个，并先发桌面通知。
- `prune` 只清单个 worktree 项目侧的 `.build_cache/.objs/.deps`；共享的 `build_cache/`
  用 `cache-clean` 整份删除，或 `--no-cache` 让某个 worktree 不参与共享。
- 主工程也要用同一份缓存时，在 main 里显式 `xmake f --ccache=y --ccachedir=<repo>/build_cache -y`；
  `cache-migrate` 会把现有的 `build/.build_cache` 搬过去，避免重编。

## 构建并发与历史播种实验

冷构建使用 `./ya` 或 `Script/agent/ya_build.py` 的统一服务：checkout lease 保护配置事务，machine 槽位保护机器预算。根据负载调整并发，不绕过服务裸跑，也不另用某台机器的绝对路径全局锁。

2026-10 的 APFS build 树克隆实验中，克隆旧 `build/` 后 XMake 仍重编；部分耗时收益来自对象缓存，不能证明播种带来增量。这个结果只说明当时实验未证明收益，不是所有配置下永远无效。日常不依赖播种正确性，优先复用已有槽位；需要重试时另立测量目标。
合并不要求立即 gc。release 与删除是不同动作，回收后重新开同条线会再次支付冷构建成本。

## 协调文件是本机状态（不入库）

换设备时对话和已开的 worktree 都不存在了，所以下面这些**只对当前这台机器有意义**，
一律保持被忽略，不要提交：

| 内容 | 位置 | 入库 |
| --- | --- | --- |
| 跨线协调表（模块名归属、共享文件规则） | .agent/coordination.md | 否 |
| 每线 STATE（goal / 决策 / 上次验证 / 下一 unit） | .agent/worktrees/<line>.md | 否 |
| 槽位记录、pid、心跳、符号链接视图 | .worktree/ | 否 |
| 构建树、对象缓存 | build/、build_cache/ | 否 |

需要跨设备复用的只有**规则本身**（skills / memories / plan），它们本来就在版本控制里。
ya_worktree.py coord 仍然校验本机协调表：重复模块名与绝对路径都报 error。

## 嵌套检出：用 `-P` 钉住项目根

xmake 从当前目录**向上**寻找工程，所以一个落在仓库内部的检出（worktree、vendored 构建、自带工程文件的子模块）
会被解析成**外层**工程，而且只打印警告：

```text
warning: You are working in the project directory(<外层仓库>) and you can also
         force to build in current directory via run `xmake -P .`
```

实测（xmake 3.0.8）：裸 `xmake` 在嵌套目录里把 `.xmake/` 写到外层，只有 `-P` 能纠正。位置很关键：

| 命令 | 形式 | 说明 |
| --- | --- | --- |
| 构建 | `xmake -P <root> -j8 --linkjobs=1 <target...>` | `-P` 在最前，目标作位置参数 |
| 配置 | `xmake f -y -P <root>` | `-P` 在最后 |
| 编译数据库 | `xmake project -k compile_commands -P <root>` | `-P` 在最后 |
| ✗ | `xmake -P <root> b <target>` | 子命令会被读成 target 名 |

`Script/agent/ya_build.py` 与 `./ya` 的 `f` / `project` 两步已经钉住 `git rev-parse --show-toplevel`，
所以 worktree 实体放在仓库内也不会再构建外层工程。仍未钉住的是 `Script/` 下若干一次性验证脚本里的裸
`xmake b`（它们在主检查出里跑，暂不受影响）。


## 子模块 `core.worktree` 失效（cannot chdir）

`git status` 在某个 checkout 里报 `fatal: cannot chdir to .../Engine/Plugins/log.cc` 时，根因通常是
共享配置 `.git/modules/<path>/config` 的 `core.worktree` 被写成了**按 worktree admin dir 深度算**的相对路径
（8 个 `..`），而它其实是相对共享 git dir 解析的，于是少两级。修法只能用 `git config --file` 改值
（`git --git-dir` 会先 chdir、死在同一个错误上），再 `ya_worktree.py repair --path <lane>` 补回子模块 worktree；
prune 无效。细节见 [子模块 core.worktree 失效](../../../memories/submodule_worktree_core_worktree_stale.md)。

## 漂移是三件事相乘，用 check 查、按下表修

加固到这一层仍是**组合爆炸**：`(git submodule) x (git worktree) x (相对 core.worktree 锚定)`，
而每个消费者从不同目录解析这个锚：

| 消费者 | 锚从哪来 |
| --- | --- |
| git | `core.worktree` 的值，相对**共享 git dir**（`.git/modules/<path>`）解析 |
| xmake | 当前工作目录向上找工程根 |
| 工具自身 | 三个都说得通：`REPO`（`__file__`）、`MAIN`（git common dir）、注册表目录 |

新症状不是新 bug，是**新的组合**。测试只能枚举想得到的组合，`check` 检查真实状态：

    uv run --python 3.12 python Script/agent/ya_worktree.py check   # 只读；接在 ./ya ci --group gates

一行一个问题，每行都带**该症状专属**的修法（历史上全说 "run repair"，其中一半会修错）：

| 症状 | 修法 |
| --- | --- |
| `[gitlink] HEAD x != gitlink y` | `git -C <path> checkout --detach <y>`（check 直接给出完整命令） |
| `[anchor]` empty / 不是 git checkout | `repair --path <这个 checkout>` |
| `[anchor]` 根因是共享 config 坏值 | `normalize`（只改 config，不重新检出，对主检出安全） |
| `[broken-view]` 目录在、view 是死链 | `ln -sfn <checkout> <view>` —— **不要** `rm`：`rm` 会删掉还在的检出，可能是别人未提交的工作 |
| `[missing-path]` / `[dead-view]` 目录已不在 | 只整理对应 slot 元数据，不删除工作树；先人工确认路径与注册状态 |
| `[bad-record]` 记录损坏、无路径或路径过期 | 将 slot 记录移到旁路备查，保留检出与子模块；不能据此判断工作树可删 |
| `[orphan-local]` 本 checkout 名下的孤儿注册 | `repair --path <这个 checkout>` |
| `[orphan-foreign]` 属于别的 slot | 不是你的问题，只报一次并写明归属；**不要**在共享 module store 里 `worktree prune`——清理作用域会覆盖其他 slot 的过期注册 |
| `[orphan-view]` 无 slot 记录的死链 | `rm <那个链接>`（只删链接本身） |

**作用域规则**：主检出的漂移是所有人的（每个 lane 的 git 都穿过它），它红就是门禁红；**你所在**的
checkout 是你的，也红；其他 slot 是别人进行中的工作，只作 note、永不导致红。一个为邻居状态变红的门禁
就是会被绕过的门禁。`--all` 才把全部 slot 当失败看（人工全机体检）。

**check 只读**：只打印，不修。需要清理时用上表那条显式、精确到路径的命令。它曾有 `--fix-orphans`
（对 module repo 整体 `worktree prune`），已删除：它只清理可回收注册，但作用域不局限于当前 slot。

**一条 lane 一个 `xmake f`**：配置在 checkout 里，不要替别人的 lane 跑 `xmake f`（会改掉对方正在用的
平台/选项）；同理不要在共享 checkout 里 `xmake f -c`。

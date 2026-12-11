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

### 子模块：每个 checkout 自己的一份模块仓

`Engine/ThirdParty/LearnOpenGL`、`Vulkan-Samples-Assets` 与 `Engine/Plugins/{log.cc,utility.cc}`
在 index 里是 **gitlink（mode 160000）**。git 要求该路径是真实目录，指向目录的软链接会让
**每一次 index 写入**失败：

```text
fatal: expected submodule path 'Engine/ThirdParty/LearnOpenGL' not to be a symbolic link
```

后果是 `git add` / `checkout` / `reset` / `status` 全部报错，而错误信息离真正原因很远，
看起来像无关故障。

主 checkout 用 git 标准布局（对象在 `.git/modules/<path>`）。每个 lane **自带一份模块仓**，
从主 checkout 的对应工作树本地 clone，不联网、不共享状态：

```bash
git -C <lane> -c submodule.<path>.url=<主checkout>/<path> submodule update --init -- <path>
```

- 模块仓落在 `<lane 的 git dir>/modules/<path>`（lane 的 git dir 是主仓 `.git/worktrees/<lane>`），
  index、refs、`core.worktree` 全是这个 lane 自己的，主 checkout 的 git 不被写。
- 删除 lane 用裸 git 即可：`git worktree remove --force <lane>`。模块仓在 lane 的 admin 目录里，
  随它一起消失，**不需要** `worktree prune`，也不会给别的 lane 留残留。
- 代价：真实检出 + 一次本地 clone。四个子模块约 **1.4 GB 检出 + 0.6 GB 模块仓**，创建约 9 秒；
  用户已明确接受（宁可占盘，也不要内容漂移，也不要共享可变状态）。

旧布局（子模块做成共享模块仓的 linked worktree）已废弃：它让所有 checkout 共用一个
`core.worktree` 值，git 按最后执行 update 的 checkout 改写它，主 checkout 可能因此
`cannot chdir`。历史见 [子模块 core.worktree 失效](../../../memories/submodule_worktree_core_worktree_stale.md)。

旧 lane 里还是 linked worktree（或拷贝、软链接）的，用下面这条就地换成独立模块仓：

```bash
uv run --python 3.12 python Script/agent/ya_worktree.py repair --path <worktree 路径>
```

## 命令

```bash
uv run --python 3.12 python Script/agent/ya_worktree.py new <name> [--base main]
uv run --python 3.12 python Script/agent/ya_worktree.py status | list
uv run --python 3.12 python Script/agent/ya_worktree.py claim <name> [--force] | release <name> | heartbeat <name>
uv run --python 3.12 python Script/agent/ya_worktree.py enter <name> | sync <name> | prune <name> | rm <name|--path DIR> [--force]
uv run --python 3.12 python Script/agent/ya_worktree.py gc [--apply]        # 回收：已合入 main 且无人持有的槽位
```

`new` 的 bootstrap 只有一步：在新 checkout 里跑 `./ya setup`——与主 checkout 同一个命令、同一段逻辑
（锁定环境含 `visual` extra → 提交钩子 → 子模块/三方树 → 共享 Vulkan SDK 链接，并认领 checkout）。
在此之前 bootstrap 自己补钩子、子模块与 SDK 而不补 Python 环境，新车道的 `.venv` 因此缺 Pillow/numpy，
首次提交会被 `gl-frame-pixels-selftest` 拒掉，看起来像改动弄坏了像素检查。旧基线没有 `./ya` 的车道保留兜底路径。

这几步的细节：四个子模块各建一份模块仓（见上），
`status` 的每行槽位下面会出现这些子模块诊断（都指向 `repair`）：

| 输出 | 含义 |
| --- | --- |
| `submodule <name>: HEAD 1234abcd != gitlink 5678ef90 (run repair)` | 检出被移走了；`repair` 会 checkout 回 gitlink |
| `submodule <name>: empty (run repair)` / `not a git checkout` | 没物化或目录不可用；`repair` 重建 |
| `orphan submodule worktree: <name>: <path>` | 旧布局残留的注册；`rm`/`repair` 会清 |
调用 `Script/ya_tools/environment/setup_vulkan_sdk_macos.py` 链接主工程的共享 Vulkan SDK。对象缓存不需要
bootstrap 做任何事：xmake 默认就是本 checkout 的 `<builddir>/.build_cache`（见下节）。跳过任何一步都会配置失败：缺子模块报
`unknown target(utility.cc)`，缺 SDK 链接报 `packages(vulkansdk) not found`。

## 对象缓存的边界

`build.ccache` 是 XMake 的对象缓存，不等于 PATH 上的 ccache 程序。上限与裁剪只有一个实现：
`Script/ya_tools/build/cache.py`。

- **目录：每个 checkout 各一份**，就是 xmake 的默认 `<builddir>/.build_cache`（`cache_dir()` 从该
  checkout 的 `xmake.conf` 读 `builddir`/`ccachedir`，所以 link 到别的 builddir 也对）。
  **不跨 worktree 共享**，这是实测结论：本树 1020 个编译单元里 884 个（86%）带绝对 `-I`，而它是缓存键的
  一部分，同一份源码在两个 checkout 里必然 miss；共享预算则更糟——在没有跨线命中的前提下，B 线的 debug
  构建会把 A 线热的 release 条目挤掉。
- **上限**：`YA_CACHE_BUDGET`（默认每个 checkout 10 GiB，`0` 关闭对象缓存）。xmake 自己没有容量上限也没有
  淘汰，只有 `clean()` 全删；一次配置编译产物约 4–5 GiB，所以没有上限时每换一次 mode/target/平台就永久多一代。
  构建成功后按 mtime 从最老的开始删到预算内，**1 小时内的新条目不删**（可能有并发构建正在读）。
  同一 checkout 内 release+debug 各一代约 9 GiB，正好卡在默认预算内；想更狠就用 `YA_CACHE_BUDGET=6G`，代价是切 mode 要重编。
- **查看与手动处理**：`./ya cache status | trim | clean`（`trim --budget 6G --dry-run` 可先看要删什么）。
  删条目只会让下次编译 miss，不会产生错误结果。
- `./ya cfg` 不再写 `ccachedir`（默认值不需要 flag，也就没有"被 `xmake f -c` 抹掉"这一层）；
  显式传 `--ccachedir=` 仍然尊重，并会作为"要活过 `-c`"的参数传给两次 `xmake f`。
- 两者同时显式时 `--ccache=n` 优先：缓存关掉，`--ccachedir=` 仍照常记进配置（参数不会丢），只是不再写入对象。

同 checkout 增量构建（`.objs`）的收益最确定，删缓存不影响它。跨 worktree 命中受绝对路径、编译参数、
预处理内容、unity 源和工具链影响，不能仅凭共享缓存目录推定路径无关或一定命中。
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
被删槽位的对象缓存随目录一起消失，其它 checkout 的缓存互不影响（各一份）。

**删除一条 lane 用 `git worktree remove --force` 就够**：任何含子模块的 worktree，不加 `--force` 都会被
git 拒绝（`fatal: working trees containing submodules cannot be moved or removed`），这与子模块是 link
还是 copy 无关。`--force` 之后，link 布局会在每个子模块仓留下一条 `prunable` 注册，用
`git -C <子模块> worktree prune` 清（只影响账面）；用裸 git 删的还要自己删 `.worktree/<name>.slot`
与视图符号链接，否则 `status` 会列出一个目录已不在的槽位。
`rm <name>` / `rm --path <目录>` 只是把这些收尾一次做完，不是唯一能删的路径。

## 边界

- 落 main 仍串行：一次一个 agent 合并，落完在 main 跑快速组再继续。
- 生成的 shader 头不手并：合并后重新生成再提交。
- 窗口化/指针测试仍独占桌面：同时只跑一个，并先发桌面通知。
- `prune` 清掉单个 worktree 项目侧的 `.build_cache/.objs/.deps`（要不要付重编代价由人决定）；
  每个 checkout 的缓存只归它自己，`rm`/`gc` 删槽位时随之消失，不影响别人。
- 缓存目录不需要任何 `xmake f`：默认就是本 checkout 的 `<builddir>/.build_cache`。想给单个 checkout
  换个位置（例如放到更快的盘）用 `./ya cfg --config-arg=--ccachedir=<dir>`，它会作为"活过 `-c`"的参数
  传给两次 configure；`./ya cache` 会按该 checkout 实际配置的目录裁剪。

## 构建并发与历史播种实验

冷构建使用 `./ya` 或 `Script/agent/ya_build.py` 的统一服务：checkout lease 保护配置事务，machine 槽位保护机器预算。根据负载调整并发，不绕过服务裸跑，也不另用某台机器的绝对路径全局锁。

2026-10 的 APFS build 树克隆实验中，克隆旧 `build/` 后 XMake 仍重编；部分耗时收益来自对象缓存，不能证明播种带来增量。这个结果只说明当时实验未证明收益，不是所有配置下永远无效。日常不依赖播种正确性，优先复用已有槽位；需要重试时另立测量目标。
合并不要求立即 gc。release 与删除是不同动作，回收后重新开同条线会再次支付冷构建成本。

## 协调文件是本机状态（不入库）

换设备时对话和已开的 worktree 都不存在了，所以下面这些**只对当前这台机器有意义**，
一律保持被忽略，不要提交：

| 内容 | 位置 | 入库 |
| --- | --- | --- |
| 跨线协调表（模块名归属、共享文件规则） | .agents/coordination.md | 否 |
| 每线 STATE（goal / 决策 / 上次验证 / 下一 unit） | .agents/worktrees/<line>.md | 否 |
| 槽位记录、pid、心跳、符号链接视图 | .worktree/ | 否 |
| 构建树、对象缓存 | build/（含 `build/.build_cache`） | 否 |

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


## 子模块 `core.worktree` 失效（cannot chdir，仅旧 lane）

`git status` 在某个 checkout 里报 `fatal: cannot chdir to .../Engine/Plugins/log.cc`，说明它还在用旧布局
（共享模块仓 + linked worktree）：共享配置 `.git/modules/<path>/config` 的 `core.worktree` 被写成了按
worktree admin dir 深度算的相对路径，而它其实相对共享 git dir 解析。新布局每个 checkout 自带模块仓，
不会再出现；遇到时用 `ya_worktree.py repair --path <lane>` 换成独立模块仓（旧值只能用
`git config --file` 改，`git --git-dir` 会先 chdir、死在同一个错误上）。历史见
[子模块 core.worktree 失效](../../../memories/submodule_worktree_core_worktree_stale.md)。

## 漂移用 check 查、按下表修

`check` 检查真实状态（测试只能枚举想得到的组合）：

    uv run --python 3.12 python Script/agent/ya_worktree.py check   # 只读；接在 ./ya ci --group gates

一行一个问题，每行都带**该症状专属**的修法（历史上全说 "run repair"，其中一半会修错）：

| 症状 | 修法 |
| --- | --- |
| `[gitlink] HEAD x != gitlink y` | `git -C <path> checkout --detach <y>`（check 直接给出完整命令） |
| `[gitlink]` empty / 不是 git checkout | `repair --path <这个 checkout>` |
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

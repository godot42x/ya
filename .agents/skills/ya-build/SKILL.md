---
name: ya-build
description: YA Engine 的 XMake 构建、项目运行、shader 生成与测试运行指南。
---

## 适用场景

- 构建失败、链接失败、目标找不到、编译参数不对
- 需要选择正确的入口进行 build / run / test
- 需要刷新 `compile_commands.json` 或重跑 shader 生成
- 需要判断应该用 `./ya` 工作流命令还是直接用 `xmake`


## 构建标志有两个轴，放错轴等于没设置

`-fexceptions` 这类标志只对**编译**命令行有效；`-sDISABLE_EXCEPTION_CATCHING=0` 这类只对**链接**命令行有效。
2026-11-04 wasm 上就栽过：`-fexceptions` 写进了 `add_ldflags`，于是每个 TU 仍以“异常关闭”编译，`try/catch` **被编译成空壳**——
而配置里 grep 得到、构建也没报错，外加链接层的 `__Unwind_RaiseException` 还在，症状变成“异常在展开、没人接住、terminate 也不响”。

判据：**不要用“配置里有这个 flag”证明它生效**，要从 `./ya b <target> -v` 里 grep **那个具体文件的那一次编译命令行**。
同族的坑还有：改 `xmake.lua` 的链接参数后直接 `xmake b` 不生效，必须重新 configure，否则你以为改了而链接行没变。

两者是同一句话的两个面：**构建系统的状态和你以为的不同，唯一可信的证据是它实际执行的那行命令。**

同一条判据也适用于宏注入：`add_defines`（含 `{interface = true}`）变更会正确让拥有方或依赖方重编，
不需要 `xmake c` 或删 build 目录。但「某个 `.o.d` 里还是旧 `-D`」只有在**构建过那个 target 之后**
才有意义——拿另一条构建命令的产物会得到假 stale（见
`.agents/memories/define_change_does_invalidate_dependents.md`）。

## 核心规则

1. 只使用 XMake；不要引入 CMake。
2. 默认宿主目标固定为 `ya-runtime`；项目构建/运行走项目参数（`./ya run HelloMaterial`，名字或 `.yaproject` 路径），编辑器走 `run-editor`。
3. shader 生成通过 `xmake ya-shader`，不要手改 `Engine/Shader/*/Generated/*`。
4. 测试使用 GoogleTest 目标；脚本侧回归是 `./ya test --suite` 下的具名套件，两者都走 `./ya test`，不另造框架。
5. 不要再为 project build/run/package 使用 legacy `--target` 语义。
6. `./ya package` 的定位是最小收集器，不默认承诺完整跨平台可分发包。
7. **`ya-game-editor` 是库，编辑器可执行文件是 `ya-runtime`。** 改了 `Engine/Source/Framework/Render/**`
   之后只建 `ya-game-editor` 不会更新 exe：`control start` 会以 `<target> is out of date with this
   build` 拒绝，绕过它则截到的是旧二进制的画面。一次建完正确集合
   （`./ya b ya-render-3d ya-render-3d-test ya-game-editor ya-game-runtime ya-runtime`），
   或让 `./ya control start --build` 先建再起；不要一个目标一次往返。


## 常用命令

### Python launcher（优先）

```bash
./ya run HelloMaterial
./ya run-editor HelloMaterial
./ya build HelloMaterial
./ya package HelloMaterial
./ya test --target ya --filter Suite.Test
./ya cfg
```

### 环境：setup 写、doctor 读

```bash
./ya setup      # uv sync --locked --all-extras + hook + 子模块/三方/SDK（幂等，唯一会安装的命令）
./ya doctor     # 只读报告：uv / 解释器 / uv.lock 一致性 / 环境 / xmake / 编译器 / SDK / hook / 可选组
```

解释器来自 `.python-version`（3.12），包来自 `uv.lock`。只读命令（`help`/`doctor`/`lint`）走
`uv run --no-project`，不会隐式同步、不会创建 `.venv`、不会下载；`./ya setup` 是唯一例外。

### 新 clone / 新 worktree 初始化

空 clone 的完整顺序（`./ya setup` → `./ya doctor` → `./ya cfg`）、worktree bootstrap 内容、
提交门禁判据与「症状 → 处理」对照表见 `references/project-init.md`。

### 构建服务与 XMake

`./ya b/build/run/test/ci` 与 `Script/agent/ya_build.py` 共用 `ya_tools.build.service`：构建持有 checkout lease，申请机器槽位，固定项目根并记录 build proof。配置走 `./ya cfg`，安装走 setup。单独的旧 build 目录锁不覆盖全部配置事务，不能代替 checkout lease。
直接 XMake 仅用于明确需要的查询、生成或诊断；普通构建和测试保留服务入口。机器资源与桌面锁见 references。

**两道资源闸门，限制的不是同一件事。** `-jN` 限制同时几个编译器，`build/limits.py` 限制
它们合起来能提交多少内存：Windows 上用 Job Object 设 `kAllocationCommit` 上限（默认物理
内存的 75%），超限时分配失败、编译报错，而不是开始换页把桌面拖死。运行时两者都会打印在
构建日志的 `[ya_build]` 那一行。

```bash
YA_BUILD_JOBS=2 ./ya b ya-core              # 立刻压并发（最高优先级，跳过所有探测）
YA_BUILD_MEMORY_LIMIT_GB=32 ./ya b ya-core # 压内存上限；非法值会被拒绝并退回无上限
```

这两个环境变量是应急手段：默认值已经按物理核、当前占用与物理内存算过，手动改只是为了让
某一次构建更保守。上限只在 Windows 生效——POSIX 上 `RLIMIT_AS` 是每进程继承语义，而 macOS
本来没出过这个问题，给它加一个没验证过的失败模式不划算；没有上限时日志会说「no commit ceiling」，
不会假装受保护。

```bash
./ya b TargetName
Script/agent/ya_build.py TargetName   # 同一构建服务的适配入口
# 门禁不要用管道收尾：ya ci 接 tail 时退出码是 tail 的，红的 gates 也会显示 success；先 set -o pipefail。
xmake run TargetName
xmake l targets
./ya cfg --mode debug
xmake ya-shader
./ya test --target ya --filter Suite.Test
```

### 共享库重建后消费者必须重链

`ya_linkage=shared` 时，模块 dylib 是消费者的链接输入：导出可见性、增删导出符号都会改导出表，消费者必须重链，否则 `./ya test` 跑的是旧二进制，运行期才报 `dyld: Symbol not found`。XMake 的链接任务只把 **static** 依赖列进依赖文件（`private.action.build.target:get_linkdepfiles`），所以根 `xmake.lua` 用 `after_load` 把每个 target 的 shared 依赖产物（Windows 用 implib）注册进 `linkdepfiles`——这是构建图里的真实依赖边，不是“每次全量重建”。

判据：

- 依赖产物更新后，构建输出里必须出现消费者的 `linking` 步骤，消费者产物 mtime 必须变化；
- 隐藏一个被消费者引用的导出符号后，构建必须在**链接期**失败（`Undefined symbols`），而不是运行期 dyld 报错；
- 无改动时构建必须零链接（修复不能退化成每次全量重链）。

已配置并构建过的 checkout 里跑探针（会 touch 依赖、构建两次并核对 mtime）：

```bash
uv run --python 3.12 python -m ya_tools.build.relink_probe --dep ya-rhi --target ya-game-editor
```

exit 0 = 依赖边生效且无改动零链接；exit 1 = 消费者没有被重链；无改动也重链同样判失败。`--dep`/`--target` 可换更短的依赖链。debug 与 release 两套配置都要跑；探针和普通构建一样持有 checkout lease 并写 `build/`。

### checkout 构建权：owner 记录（不是锁）

同一个 checkout 只允许它的 owner 构建。强制点在 `Script/ya_tools/build/lease.py` 的租约事务：
在等 kernel flock **之前**先读 `build/.locks/checkout-owner.json`，不是 owner 就直接拒绝，不会等到超时才报。

身份按顺序解析，拒绝信息里会打印这次用的是哪一条：

1. `YA_CHECKOUT_OWNER`（显式，最高优先级）
2. `dsh:$DSH_SESSION_ID`（每个 agent 会话独立）
3. `local:$USER`（身份相同，但只有交互终端且无 `DSH_SESSION_ID` 时才算「人」；脚本/定时任务解析成同一 id，来源标为「非交互终端」，不享受豁免）

```bash
./ya b --claim-owner ya-runtime       # 认领/接管后再构建；test / run / run-editor / cfg 同样接受
./ya setup                            # 新检出唯一允许默认认领的入口
YA_CHECKOUT_STEAL=1 ./ya test ...     # 脚本里等价于 --claim-owner
YA_CHECKOUT_OWNER=alice ./ya b ...    # 换一个身份；已经是记录里的身份时不需要
```

规则要点：

- **没有记录就拒绝**，不会静默认领；只有 `./ya setup` 会认领无主 checkout，且绝不夺走别人的。
- 记录**不是锁**：没有 TTL、不探测 owner 是否还活着。`--claim-owner` 无条件成功（唯一例外是并发认领时你是输家，会被告知赢家 id），接管追加到 `build/.locks/checkout-owner.log`（最多保留 50 条）。
- 记录损坏/不可读时拒绝并提示 `--claim-owner`，不崩、也不静默重写。
- `reading`（跑已构建的二进制、发布调试环境）同样检查，外人不能在你的树里跑。
- **main 不检查 owner 记录**：owner 机制只用来隔离并行 agent 车道，main 是串行且已被 kernel lock 排他，记录在那里只会把人挡在自己的树上（例如一个早已结束的会话留下的 `dsh:*`）。判定点是 `lease.is_canonical()`，只对 worktree 生效。
- **交互终端里的人是根 owner**：`is_human()` = 无 `DSH_SESSION_ID` 且 **stdin** 是 tty（stdout 被重定向成日志不影响）。这是必要的判据——只认 `local:$USER` 会让一个忘了注入 `DSH_SESSION_ID` 的 agent 启动器冒充人类绕过车道隔离。
- 这是每个 checkout 的本地状态（`build/` 不入库）：**已有 worktree 升级后第一次构建前，先 `./ya b --claim-owner` 或 `./ya setup` 认领一次**。
- 拒绝是用户错误：非零退出、无 traceback、不附 usage/帮助（只打印这条消息）；消息里有 owner id、认领时间、worktree 路径、本次身份解析来源和两条出路。

### 跨平台入口：agent 脚本只用 Python

不要把某台机器验证通过泛化成全平台支持；平台能力以当前构建和测试证据为准。**`Script/`、`Example/`、`Engine/` 下不允许
`.sh`/`.bash`/`.zsh`/`.command`**——它意味着“在我机器上能跑”，Windows checkout 直接跑不了，
而这些脚本里的逻辑没有任何一条必需 POSIX。写成 `Script/*.py`（`uv`）就到处都能跑，而且仓库里
已有的 agent 脚本本来就是这个形态。

唯一例外是**仓库根目录的引导器**：那里的 `.sh`/`.bat` 可以存在，但只能转发到 Python 入口
（给人双击的启动器），不得含逻辑。

判据由 `Script/ya_tools/checks/check_no_shell_scripts.py` 执行（已接入 `./ya ci` 的构建前门禁）：

```bash
uv run --python 3.12 python -m ya_tools.checks.check_no_shell_scripts
```

写脚本前先想清楚三件事，它们过去由 shell 提供、Python 里要显式做：

| 需求 | shell | Python |
| --- | --- | --- |
| 原子占位 | `mkdir lock` | `os.mkdir()`（同一个系统调用，同样原子） |
| 判断 pid 活着 | `kill -0 $pid` | `os.kill(pid, 0)` |
| 退出时一定清理 | `trap ... EXIT` | `try/finally`，且**被清理的路径必须在 `try` 之前就存在** |

最后一行是踩过的坑：把 `acquire()` 写进 `try`、在 `finally` 里读它的返回值，一旦 `acquire()`
抛异常，`finally` 会因变量未定义再抛一次，把原始异常吞掉——等同于 shell 里 `set -u` 下
`trap` 读到未绑定变量、清理没跑。

### 跑全部测试（group）

每个测试 target 都带 `set_group("test")`，所以全量测试不需要手维护 target 列表：

```bash
xmake test       # 跑 test group 里的全部 target
xmake b -g test  # 只构建全部测试 target
xmake r -g test  # 只运行（构建已就绪时）
./ya test        # 只跑默认的 ya-testing 一个目标（--target 换目标，--filter 筛用例）
```

`./ya test` **不等于** `xmake test`：前者是一个目标，后者是整组。两者都不能替代另一者——整组是
"修完再跑"的闸门，单目标是定位时的最小循环。

### 脚本回归：一张表，两个入口

```bash
./ya lint                                   # 免构建检查：与 ci 的 gates 阶段同一张表
./ya lint --list                            # 条目、依赖、失败含义（regression / stale）
./ya lint --only python-syntax              # 只跑一条
./ya test --list-suites                     # 脚本套件：用途、依赖、是否构建、是否占桌面、成功判据
./ya test --suite scripts                   # 整张检查表
./ya test --suite scripts/rpg-validation    # 单条（RPG 静态 validation：文档/locale/stub/driver）
./ya test --suite rpg                       # RPG 窗口 e2e（占桌面锁、需 GPU，不进矩阵）
```

**宏归属**：`add_defines()` 的名字必须带归属前缀（引擎 `YA_*`，插件用自己的前缀如 `LOG_CC_*`／
`UTILITY_CC_*`）。define 是全局命名空间，撞名不会报错——先被包含的那个赢，输的一方整段分支被编掉。
判据：`./ya lint --only macro-prefix`（同时查「发射」与「消费」两侧；只改一侧的改名会被它抓住）。

表在 `Script/ya_tools/checks/__init__.py`，行是数据：脚本、参数、机器前提、**失败含义**、修复命令。汇总分三类，
不要压成一种红：

| 状态 | 含义 | 处理 |
| --- | --- | --- |
| ENV | 这台机器没准备好（缺环境/缺 configure/缺 compile_commands） | 行自己打印修复命令（多为 `./ya setup` / `./ya cfg`） |
| STALE | 生成物落后于源（设计 token、shader 表、ui 文档、worktree 状态） | 按提示重新生成，**不要改生成物** |
| FAIL | 真回归 | 修代码 |

`xmake test` 这个 action 定义在 `Engine/Test/Test.xmake.lua`（两个 profile 都 include）。
group 内 target 顺序由 xmake 决定，**遇到第一个红 target 就停下**：它是“修完再跑”
的闸门，不是“汇总报告”。要单独定位时直接 `xmake r <target>`，不要用二进制路径直接跑
（`set_rundir` 把工作目录钉在仓库根，直接跑会让相对资源路径失效，产生假失败）。


## 窗口化测试与桌面占用

- 窗口化测试按「需要桌面做到什么」分成两个目录、两个 group、两个 target
  （`Engine/Test/Source/Windowed/` → `ya-windowed-test`，
  `Engine/Test/Source/WindowedPresent/` → `ya-windowed-present-test`）：
  - `xmake test-windowed`：只需要窗口存在（创建/销毁/尺寸都在本进程内），无人值守可跑。
  - `xmake test-windowed-present`：需要合成器真的上屏、窗口管理器真的投递几何事件
    （acquire/submit/present 循环、minimize/restore、resize soak）。没人看着桌面时
    `vkQueuePresentKHR` 会一直阻塞，所以这档**不进例行 sweep**，只在有人在场时跑。
  两个 task 都是「`xmake b -g <group>` 后按 target 名跑」（`xmake r -g` 会先构建全部默认
  target，任何一个无关的坏 target 都会把门带红），cli 直接跑：`xmake b -g test-windowed`
  + `xmake r ya-windowed-test`。
  两个 task **不取桌面锁**：在本机独占桌面时直接用它们；机器上还有别的 worktree 或你不确定
  桌面是否空闲时，改用 `Script/agent/ya_windowed_tests.py --group windowed|present|all`，
  它取 **全局桌面锁**（`ya_lock.py --kind desktop`，跨 worktree 串行）并在开始/结束弹通知；
  `--dry-run` 只打印它将执行的 xmake 命令。
- `Example/2DRpgPrototype/Tests/Automation/ci_rpg_tests.py` 还会在开始与全部结束时通知。只有移动真实系统指针的用例
  （`settings_locale` / `dialogue_page` / `battle_mouse`）在前后额外提示「请勿操作鼠标/键盘」。
- `--list` 标出这些用例，`--notify-test` 只发一条通知验证通道。
- 通知默认开启：`YA_DESKTOP_NOTICE=0` 只保留终端行，`=1`/`=2` 是逐级 dry-run。
- 通知只回答「能不能切回去工作」，不代表窗口不抢焦点；纯窗口用例仍可能把窗口带到前台。

## 何时用哪种入口

1. 日常构建 / 运行 / 刷新 compile commands，优先用 `./ya`；环境问题先 `./ya doctor`，提交前按影响范围选择 lint。
2. 需要查询目标、诊断特定 XMake 行为时使用直接入口；不要让多个裸构建绕过服务预算或 checkout lease。
3. 需要刷新工作区构建配置时，用 `./ya cfg`。
4. 需要重建 shader 头时，用 `xmake ya-shader`。
5. 需要收集最小项目包时，用 `./ya package <project>`。
6. 需要跑模块边界矩阵（engine/gui × shared/monolith）时，用 `./ya ci`；`--group` 只跑一格。
7. 若问题已经进入平台发行、app bundle、签名、图形驱动分发，先明确那不是当前默认 package 目标，再决定是否单独扩工作范围。


## 细节参考（按需读，不要全载）

| 何时读 | 文件 |
| --- | --- |
| 启动 target / 项目 / editor、worktree、实例与生命周期 | `references/launch-modes.md` |
| profiling、共享缓存、多 agent 并行构建锁 | `references/profiling-and-locks.md` |
| 持久 worktree、槽位文件、跨 worktree 缓存复用 | `references/worktree-first.md` |
| 构建或测试报错的排查顺序 | `references/troubleshooting.md` |
| wasm 能力门禁：能力面、baseline、红/绿证据、缓存与耗时 | `references/wasm-capability-gate.md` |
| lint 的流程：三种入口、四种 kind、加一项检查的步骤 | `references/lint-pipeline.md` |
| 脚本 API 注册、Lua 注解 stub 生成与校验 | `references/script-api-stubs.md` |

## 相关 skills

- `vscode`：处理任务、launch 配置、compile_commands 与调试链路
- `profiling`：profile 模式、automation trace、低噪音性能冒烟
- `render-arch`：改到 shader、RenderRuntime、后端边界时一起看
- `resource-system`：资源链路改动引起的编译或生成问题时一起看
- `material-flow`：材质 shader / UBO 变更引起的构建问题时一起看
- `cpp-style`：修编译错误同时保持风格与最小改动时一起看
- `code-review`：构建修复后的通用自检；崩溃和运行时异常转 debug-review


## 不建议的方向

1. 不要在仓库里引入 CMake 文件或 CMake 专用说明。
2. 不要直接修改生成文件来“修构建”。
3. 不要把 VS Code 专属问题误判成构建系统问题。
4. 不要在一次修构建时顺手做无关重构。


## 退出条件

- 用户知道该用哪个命令入口
- 构建 / 运行 / 测试 / shader 生成路径至少有一条明确可用
- 问题已收敛为构建配置、生成链、目标选择，或已转交给更合适的 skill

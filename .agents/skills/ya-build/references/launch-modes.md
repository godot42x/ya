## 两种启动模式

仓库只有两类入口，按"是否经过引擎项目流程"区分，不要混用：

### 模式 1：直接运行某个 target（xmake / ./ya b|r）

适用于 standalone 可执行 target（GUI example、测试、引擎模块），不经过
`./ya` 的项目流程：

```bash
# GUI example（只链接 GUI closure，不依赖 Scene/ECS/Host/Editor）
xmake b GUIWorkbench && xmake r GUIWorkbench                 # retain-mode 工具 app
xmake r GUIWorkbench --smoke-actions                        # 端到端自动化（退出码=PASS/FAIL）
xmake b ya-gui-minimal-host && xmake r ya-gui-minimal-host --exit-after-frame=30

# GUI 测试 target
xmake b ya-gui-widgets-test && xmake r ya-gui-widgets-test
xmake b ya-gui-closure-test && xmake r ya-gui-closure-test
xmake b ya-gui-workbench-workspace-test && xmake r ya-gui-workbench-workspace-test

# ./ya 等价（薄包装，一条命令一个 target）
./ya b GUIWorkbench
./ya r GUIWorkbench -- --smoke-actions
./ya test
```

### 测试源码布局（新增用例时看这里）

`Engine/Test/Source/` 按**门禁（gate）**分目录，每个 target 用目录 glob 收源码
（`ya_test_sources("Support", "<Gate>")`），所以新用例只要放进对的目录就自动进闸门，
不需要改 xmake：

| 目录 | 谁编译它 | 说明 |
| --- | --- | --- |
| `Support/` | 全部测试 target | 共享 runner (`TestEntry.cpp`) 与测试辅助头（如 `TestSource.h`） |
| `Integration/` | 仅 `ya-testing` | 需要整条引擎链路（App/Scene/Editor/Runtime）的用例 |
| `EcCore` `ResourceCore` `Render2D` `Render3D` `ResourceRuntime` `RhiVulkan` | 对应 closure target | 只链接该模块的闭包回归 |
| `GuiDeclarative` | `ya-gui-declarative-contract-test`、`ya-gui-widgets-test`、`ya-gui-closure-test` | declarative 契约 |
| `GuiWidgets` | `ya-gui-widgets-test`、`ya-gui-closure-test` | 只依赖 widgets 的契约 |
| `GuiFramework` | `ya-gui-closure-test` | 需要整个 GUI closure |
| `GuiHost` | `ya-gui-headless-host-test` | host / 窗口 / chrome |

两条硬约定：

1. **不要用子节点下标定位控件**：布局会变，下标会静默变成 `nullptr` 让断言失效。按
   authored key（`_stableKey`，直构控件在 `_name`）或类型查找，见
   `EditorPropertyGraphTest` 的 `findControlByKeySuffix`。
2. **读源码文本的用例**用 `#include "TestSource.h"` 的 `readEngineSource()`：它按仓库根
   标记（`Engine/Source` + `Xmake`）向上查找，不要写 `__FILE__` 加固定 `../..` 层数——
   用例换一个 suite 目录就会静默读到空文件。

### 模式 2：项目相关 / editor（./ya <command>）

适用于 game 项目（`ya-runtime` + `.yaproject`）与 editor：

```bash
./ya run HelloMaterial
./ya run-editor HelloMaterial
./ya build HelloMaterial
./ya package HelloMaterial

# 自动化冒烟：跑 N 帧后自动退出（名字、路径都行）
./ya run Example/HelloMaterial/HelloMaterial.yaproject \
    -- --exit-after-frame=120 --log-level=warn
```

要点：

- `./ya` 的项目子命令只负责引擎项目流程（`cfg / build / run / run-editor /
  package / test / control`）；GUI/模块/测试 target 用 `./ya b|r` 或直接
  `xmake b|r`；
- `GUIWorkbench --smoke-actions` 是端到端自动化冒烟（走真实事件路径驱动
  workbench 交互），PASS/FAIL 决定退出码；
- GUIAppHost 默认开启 vsync（FIFO）；关闭 vsync 会退化为 Immediate present，
  直出 swapchain 会出现撕裂/闪烁；
- GUI example 属于 gui profile 也能构建：`xmake f --ya_profile=gui` 后构建同一批目标。



## 实例与生命周期（多 agent / 长驻运行）

需要驱动引擎（自动化、脚本、MCP、截图、回归）时，**走 `control` 入口，不要手搓启动命令**：

```bash
./ya control start --project Example/HelloMaterial/HelloMaterial.yaproject
./ya control start --project <p> --json       # 结构化结果，脚本不要刮 stdout
./ya control status
./ya control call --project <p> game.ui.query '{"entry": "TitleMenu"}'
./ya control call --method --project <p> capture_screenshot '{"path": "/tmp/a.png", "target": "viewport"}'
./ya control mcp --project <p>        # stdio MCP，工具目录 = 引擎 list_commands
./ya control stop --project <p>       # 退出；不听话则 SIGTERM→SIGKILL
```

**控制通道有两个命名空间，不能互换**（`ya_tools/control/rpc.py` 把它们做成两个函数，
`control call` 用 `--method` 显式选原生方法（默认是脚本命令），失败不自动回退）：

| 命名空间 | 是什么 | 例子 | 入口 |
| --- | --- | --- | --- |
| 原生自动化方法 | 方法表直接按名字分发 | `capture_screenshot`、`set_editor_camera`、`set_render_pipeline`、`eval_js`、`quit`、`list_commands` | `control call --method`、`Session.call` |
| 脚本命令 | 必须经原生 `invoke`（`{name, args}`）转发 | `scene.load`、`entity.list`、`component.set`、`input.inject_key`、`game.ui.query` | `control call`（默认）、`Session.command` |

同一份客户端（`ya_tools/control/rpc.py`）里 `method()` 与 `command()` 是两个函数，`RpcClient` 不提供"猜"的入口；MCP 桥的 `--call` 用 `--raw` 表示"这个名字是原生方法"。

**Game UI 的读与点是 `game.ui.query` / `game.ui.click`**（`ui.query`、`ui.click` 已不存在，
没有任何兼容别名）。脚本命令的权威列表在引擎的注册点：`GameRuntime/ScriptApi*.cpp`、
`GameRuntime/EditorModule.cpp`、`GameRuntime/GUI/GameUI/GameUIHost.cpp`；原生方法在
`GameRuntime/Automation/AppAutomationControlService.cpp` 与 `Framework/App/Control/`。

MCP 的 `tools/list` 只覆盖脚本命令与 `eval_js`：引擎不发布原生方法清单，所以那不是
"完整能力表"。要调原生方法用 `control call --method`（MCP 会对未知名字直接报错，
并指回这条命令）。

`control start` 的行为就是「有则接入、无则只起一个」：

- 同 project 同模式已有实例 → **直接复用**（打印它的 pid 与端口），不再开第二个进程；
- 需要新起时，自己挑空闲端口、脱离当前 shell 存活，并**默认带 30 分钟墙钟上限**
  （`--lifetime 0` 才是显式取消）；
- 实例把自己登记在 `tempfile.gettempdir()/ya-instances/*.instance.json`（pid/project/mode/
  controlPort/启动时间），所以「谁在跑、端口是多少」是查询而不是猜；
- 进程被 SIGKILL 后记录可能残留，`status`/`stop` 会按 pid 存活情况清掉，不必手工删文件。
- **`start` 成功 = 拿到可驱动的会话**：记录里 `controlPort` 为 0 的活实例不返回成功，
  而是报 "cannot be driven" 并给出 `stop` + `start` 两条命令；新起的实例必须**自己 pid 的
  记录**出现且端口被接受（身份由 pid 定，不是"端口能连上"）。
- **谁起谁清**：`Session`（`ya_tools/control/session.py`）带 `owned`。脚本自己启动的实例
  `owned=True`，`close()` 负责结束它（退出/超时/中断路径都会 reap）；附着到别人实例的
  `owned=False`，`close()` 只放手、不 stop —— "清理"不得停别人的会话。
- 探针/驱动脚本不要自己拼 socket、挑端口再刮 stdout：用 `ya_tools.control` 的
  `Session` / `RpcClient`（端口用 `pick_port`），或者只用 `./ya control`。
- **起实例统一在 checkout 租约里**：`start(project, mode)` 不传 `launch` 时，由共享实现
  在构建包的 `lease.reading` 内解析 artifact/env、spawn、等到就绪，**就绪即释放**。
  所以 RPG/Snake/isolated runner 与 CLI 走同一条边界，不需要各自记得加锁；显式传
  `EngineLaunch`（fake engine、手工二进制）表示"这个二进制由调用方保证"，不读配置图、
  也不取租约——它不会假装读 XMake 图。
- **停不掉的实例是失败，不是日志**：`Session.close` / `stop_matching` 在实例拒绝结束时
  **抛 `SessionError` 并保留 instance 记录**（`status` 仍列得出来、可以重试），
  `control stop` 用返回的失败退出 1。不要靠匹配某句英文来判断成败——文案会改，返回值不会。

引擎侧的同一条规则（`ya-runtime`，game 与 editor 同一套入口）：

- 同一 project 同一模式只允许一个实例；第二个实例立刻以退出码 1 停止，日志给出
  `Refusing to start '<project>|editor': already running as pid <PID> (automation control port <p>)`
  —— 消息里直接给出可接入的端口，接到活的那一个而不是再起一个。不同 project 可以并存
  （合法的双开），锁由内核在进程退出或被 kill 时释放，不需要手工删锁文件。
- 长驻运行（agent 调试、录制、自动化）统一带上墙钟上限 `--max-lifetime-seconds=<s>`：
  到点退出码 0，日志 `App loop exited: reason=max-lifetime after N frames, Ts`。
  `--exit-after-frame` 只数帧，挡不住卡住或闲置的进程，墙钟才会。
- 请求了 `--automation-control-port=<p>` 而端口已被占用时，启动直接失败（退出码 1，
  `automation control port <p> is already in use`），不会出现「进程看起来健康、但自动化
  调用实际打在别人身上」。
- 脚本里 Popen 起引擎的：`engine.kill()` 杀的是启动器（`ya`/`xmake`），**不是引擎**。
  这类 harness 必须给引擎传 `--max-lifetime-seconds`，否则 harness 自己死掉就留下孤儿。
- 实例必须可发现、可停、默认有 deadline：`./ya control start` 有则接入、无则起一个。
  `status` 里出现不认识的 pid 时，先怀疑有绕过 control 的启动路径，而不是先怀疑锁失效。
  四个根因（没有发现渠道 / 帧预算挡不住闲置 / 端口占用静默降级 / kill 杀错进程）见
  `../../../memories/control_instance_lifecycle.md`。
- 收工前确认没有自己的残留实例：

```bash
./ya control status
ps -ax -o pid,etime,command | grep ya-runtime | grep -v grep
```



### 脚本化实例的窗口策略（无人值守的运行不许抢焦点、不许挡屏）

判据是"这次运行有没有人在看"：截图、smoke、parity 探针、被工具驱动的实例都属于**没有人看**。
这类运行必须满足两条，缺一条就会打断机器前的人（双屏下尤其明显：窗口弹在正中，挡住正在读的东西）：

1. **不抢焦点**：引擎对 `--screenshot` / `--automation-config` 的运行默认 `bNotFocusable`；
   `./ya control start` 也对工具实例默认追加 `--no-focus`。要看画面的人显式说 `--focus`。
2. **不占屏幕**：没有任何显式位置的运行会被放到**主屏工作区右下角、只留 96×96 px 在屏内**
   （`WindowCreateInfo::bPeekAtScreenEdge`）。显式 `--window-position=x,y` 优先；
   位置由窗口层在窗口创建后查询显示器得到——在那之前视频子系统可能还没起来，显示器查询一律为空。

新增任何"跑一次拿结果"的脚本时，照这个来：`--no-focus`，让引擎默认摆位，不要自己算坐标，
也不要指望窗口管理器把它放到不碍事的地方。

# 项目脚本架构审查

审查日期：2026-11-05。状态：审查完成，重构未实施。

## 结论

保留 XMake 作为唯一构建系统，保留 Python 承担开发工作流、控制客户端、打包与验收编排。问题在职责与事实源的归属，不在两种语言同时存在。优先收敛公共实现，再按所有者移动文件；只挪目录会把现有重复搬到新位置。

已有统一人用入口 ./ya，不需要再造入口。应补齐新检出路径、依赖声明和任务分组，让现有入口可发现、可解释。MCP 与 control 的适配层可以分开，共享同一个控制客户端和实例生命周期。

## 基线与方法

- 初始 HEAD：4b8effda2fa4749b7bc75804c4c4f72735dd6f75，main。审查读取当前工作树；存在其他工作线未提交改动，不是纯 HEAD 快照。
- Script 下已入库文件 150 个：145 个 Python、1 个 MJS，另有 2 个说明文件、1 个 JSON、1 个 HTML。脚本约 3.5 万行。
- 根目录平铺 30 个 Python，约 8.4 千行；automation 有 95 个脚本，其中 2d-rpg 有 55 个、约 9 千行。
- ya_cli 有 7 个 Python、约 2.2 千行。最大的工作树脚本包括 ya_worktree.py、ya_bundle_tool.py、compile_probe.py；体积只用作阅读负担指标，不直接判死或要求机械拆文件。
- 排除未入库的 Script/automation/render/pose_matched_probe.py，不把它作为既有架构债务或删除目标。排除缓存、日志与本地 Saved 产物。
- 盘点全部入库路径，结合命令表、构建规则、导入与调用方搜索，逐段核验关键链路及重复样本；并非逐行审完所有脚本。零文本引用不等于死亡，外部手工调用与动态导入仍需确认。
- 临时审计进程先报告失败，随后三份审计均延迟交付。重要发现已由 lead 复核；未核实的统计、运行时推断不提升为结论。
- 收尾 HEAD 曾推进至 75d623cc24e542dea767fd62346cc1aa31b39736；初始 HEAD 至该点没有本次核验的 Script/入口/Shader 构建规则路径提交。

### 分组快照

| 范围 | 脚本数 | 当前职责 |
| --- | ---: | --- |
| Script 根 | 30 | setup、lint、gate、打包、MCP、项目 runner、诊断混放 |
| agent | 9 | worktree、构建调度、锁、证明、桌面通知等 |
| ya_cli | 7 | 命令解析、XMake 调用、实例控制、配置解释 |
| automation/2d-rpg | 55 | 特定 RPG 玩法、测试、客户端与截图工具 |
| automation/render | 16 | 渲染后端、AA、阴影、运行时冒烟与探测 |
| automation 根 | 10 | 多数为静态检查，另有端口与 UI 格式化 |
| automation 其余 | 14 | GUI、editor、billboard、sprite2d、snake、wasm、web |
| perf 与 renderdoc | 5 | 基准、场景生成、RenderDoc 分析 |

## 当前调用关系

1. ya / ya.cmd → uv → ya_cli.cli → commands.command_table，共有 14 个顶层命令。
2. cfg → xmake.apply_config → setup_workspace → 子模块、第三方目录、macOS SDK → xmake configure 与 compile_commands。
3. 原生 build/run/package → xmake.build_targets → 直接 xmake b；test 也直接构建并运行 ya-testing。
4. Web package → 动态导入 automation/wasm/web_frame_check.py → 快照配置 → configure wasm → agent/ya_build.py → ya_bundle_tool.py → 恢复配置。
5. control start/status/stop 负责实例；control call 派生 ya_mcp_bridge.py --call；control mcp 通过 exec 进入同一个 bridge。
6. ci → 若干固定前置检查 → CI_CELLS 中选定的矩阵；ci_rpg_tests.py 是独立的窗口套件，未接入矩阵是显式选择。

## 发现（按影响排序）

### F0：RPG 验收直接删除正常游戏存档（P0）

性质：确定的数据破坏代码路径；未实际执行删除。

title_screen.py 与 campaign_save_resume.py 都把 SAVE 固定为 Example/2DRpgPrototype/Content/Saves/campaign.save.json，main 在启动引擎前直接 unlink，末尾还清理同一路径。Campaign.lua 的 Campaign.savePath 与项目 runtimeWrites 均指向该正常运行存档区。若已有玩家存档，会被测试删除；即使随后启动失败也不会还原原内容。

建议：在其他测试和目录迁移之前先隔离每次运行的可写根。测试只能清理自己创建的临时数据；不要采用“备份正常存档→删除→恢复”这种仍会干扰同时游戏的方案。真实存档哨兵在成功、失败、中断后必须逐字节不变。本轮未运行这两个脚本。

### F1：新检出的依赖闭包不完整，入口说明存在矛盾（P1）

性质：确定的配置与文档缺口；未实测空机首跑。

- 根 .python-version 已固定 3.12，ya 与 ya.cmd 已通过 uv 启动，这是应保留的基础。
- 根 requirements.txt 仅声明 json5；run_backend_parity.py、bias_margin_probe.py 等直接导入 numpy / PIL。没有 pyproject.toml、uv.lock 或其他 requirements 文件声明这些依赖。
- Shader.xmake.lua 使用 uv --offline --with-requirements 执行生成器；setup_workspace 没有预热该依赖环境的步骤。首次生成器是否成功依赖机器已有缓存，空机需要实际证明。不能因此删除 requirements.txt：shader_config.py 确实使用 json5。
- README.md 与 Docs/README.zh-CN.md 仍推荐不存在的 Makefile，并保留旧目标和布局说明。
- .githooks/commit-msg 直接执行裸 python3；RenderDiagnosticsService.cpp 用 python3（Windows 为 py -3）调用 rdc_pass_summary.py，而脚本含 3.12 f-string 语法。版本选择绕过声明环境；旧解释器会拒绝解析，真实是否触发取决于父进程 PATH，本轮未点编辑器复现。应统一解释器，不要求全部脚本兼容系统旧 Python。
- project-init.md 要求 setup → hook 安装 → cfg；cfg 本身又执行 setup，hook 则主要在 ci 才自动安装。初始化政策分散。该文档仍描述旧的子模块物化方式，与根 AGENTS 的 linked worktree 规则不同。

建议：根 pyproject + uv.lock 管理可复现依赖，图像验收与 Web 工具链按可选组组织；setup 完成明确的开发环境初始化，doctor 只检查和解释，cfg 只配置构建。入口预先要求 uv/C++ 工具链/XMake，不能声称一个尚未安装 uv 的机器能直接运行依赖 uv 的 setup。

### F2：构建调度、证明与配置边界没有统一入口（P1）

性质：已证实的调用路径差异；并发覆盖与额外重建是风险，不声称本轮复现过。

- 原生 xmake.build_targets、commands.b/r/test/ci 直接运行 XMake；agent/ya_build.py 才取得机器槽位并记录 build proof。Web package 已使用后者。
- ya_capability_gate.py 在证明缺失或过期时会通过 wrapper 补一次构建；因此普通入口构建完成不必然获得同一套可验证证明，不能误报为所有原生构建都会直接 AMBER。
- 配置根钉住也不一致：agent wrapper 与 Web configure 使用 -P，apply_config 中三次调用没有同样处理。
- Web package 快照与恢复的是 checkout 共享 .xmake 状态。没有看到覆盖 configure/build/restore 全周期的 checkout 锁；仅有不同输出目录或机器构建槽位不能隔离该状态。

建议：抽出统一构建服务，负责项目根、配置、目标查询、机器调度和证明；agent wrapper 成为内部适配器。配置变更与其使用期要形成单一 checkout 租约，显式处理重入，不能只给更多脚本各加一把锁。仍由 XMake 决定目标依赖、编译参数与增量构建。

### F3：正式 Web 打包反向依赖验收脚本（P1）

性质：已证实的依赖方向问题。

commands._load_wasm_check 动态加载 automation/wasm/web_frame_check.py，正式打包使用其中的 snapshot_state、restore_state、工具链定位和 CONFIGURE_ARGS；后者又借用 compile_probe.py 的解释器选择。共享实现的动机正确，但能力放在了验收消费者里，移动或精简测试会影响正式产品流程。

建议：将配置快照/恢复、工具链与构建环境提到生产 build/environment 服务。CLI、编译探针、Web 帧验收分别调用它；保留现有配置恢复校验，不能在搬迁时丢掉。

### F4：控制客户端重复，适配器分开本身合理（P1）

性质：已证实的机制重复。

- 已入库文件里有 21 处同类 RPC 定义候选（20 个顶层函数、1 个 Rpc 类），不等于 21 段逐字相同代码。
- 已逐段对照 control.rpc、bridge.rpc_call、RPG shot.rpc / battle_combat.rpc 与 snake.rpc：都重复连接、组包、按行接收、ok/error 解包，超时与异常/结果处理已有差异。
- 对全部 145 个 Python 的函数 AST 做跨文件完全相同匹配（忽略位置、至少 12 行）得到 6 组；其中一份 20 行 rpc 在 11 个 RPG 文件重复，start_with_port 存在 5 份、4 份及两组各 2 份重复，editor/sprite2d 则共享两份 24 行 call。它们是具体提取候选，不能按名字自动删除。
- control.free_tcp_port 与 automation/ports.free_tcp_port 的函数体相同。
- MCP 并不是另一套引擎：control_call 与 control_mcp 已路由到 bridge。应删除底层机制重复，不应把协议适配、命令解析和实例管理压成一个大文件。

建议：唯一 RPC 客户端 + 实例目录/会话服务；CLI 和 MCP 是两个薄适配器，项目 driver 只封装游戏语义。普通调用不应每次再起一串 CLI/bridge 子进程；具体性能收益尚未测量。

### F4a：文档中的截图命令进入错误命名空间（P1）

性质：已核验的控制入口缺陷。

根 AGENTS.md 示例 control call capture_screenshot 默认经 bridge.main 包装为 invoke(name=capture_screenshot)。ScriptApiRegistry::invoke 只查询脚本 API；capture_screenshot 实际注册于原生 automation 方法表，未注册为脚本 API。现有 --method 可以显式调用原生方法，但示例未带该参数。mock 已证实错误包装，C++ 分发链已逐段核对；未启动真实引擎。

MCP 的 tools/list 也只来自脚本命令与 eval_js，不能把它的工具面当成完整原生方法表。建议共享客户端显式区分原生 method 与脚本 command，文档和 MCP 暴露范围要说清；不要自动失败回退。

### F5：多个 runner 自建生命周期，清理的是包装进程（P1）

性质：明确的实现与所有权缺口；未启动真实引擎复现残留。

Billboard、Sprite2D、WidgetTree runners 都有 build → Popen(ya run...) → 探测端口 → 运行脚本 → kill 包装进程的逻辑。注释已经承认杀包装器不会保证结束引擎，因此另加 lifetime 上限。端口能连通也不证明连到预期 PID 的实例。

control.py 已有实例记录、PID 等待、退出升级和寿命策略，应收敛为可复用 Session。正常演示允许 attach；隔离测试必须区分自己创建的实例与别人已有实例，不能借统一接口之名停止他人的会话。有限帧离线截图与交互 RPC 可保留不同运行模式，共用进程/日志/超时基础。

此外，control_start 发现已有实例就直接返回，不要求 controlPort 有效；control_attach 对同样状态却会拒绝。用实际字符串 record 形状 mock 已复现：端口为 0 时打印 not drivable，函数仍正常返回。start 的“成功”应表示拿到可用控制会话，并提供结构化结果，避免 RPG driver 从 stdout 刮端口。

### F6：存在可确认的失效旧入口（P1）

性质：确定的坏调用，非猜测的“死脚本”。

Script/run_billboard_test.py 构造 Script/test_billboard.py 路径并执行，该子脚本在磁盘与索引均不存在。automation/billboard 已有 run_billboard_isolated.py 与 test_billboard_isolated.py，且目录 README 将它们列为保留入口。旧 runner 必须移除或合并功能；删除前确认外部调用，仓库内调用/文档与生命周期验收应一起更新。

### F7：项目专用自动化、引擎集成与静态检查混放（P2）

性质：已证实的职责混放；移动本身不是 bug 修复。

- RPG driver 写死 2DRpgPrototype、Town/Camp/Battle 场景和玩法规则；这 55 个脚本应随该项目维护。snake/play.py 同理。
- install_login_item.py 专门操作 TrayMonitor.app / launchd；应归 Example/TrayMonitor 的工具范围。
- render、editor、billboard、sprite2d 验证的是引擎能力，使用 HelloMaterial 作为 fixture 不足以证明都归 HelloMaterial。保留跨项目集成测试归属，或之后提炼专用 fixture。
- GUIWorkbench 页面场景、视觉基线/项目 runner 可归该 Example；GUI 框架闭包/宿主能力矩阵仍是引擎集成。
- automation/check_*.py 多数是静态检查，不属于运行时 automation。Engine/Shader 中的生成器与 Design/regen.py 已体现按所有者归属，不应全部搬回 Script。

### F8：任务覆盖与成功含义不够可发现（P2）

性质：确定的文档/实现矛盾，加上防误用风险。

- ya-build skill 写 ./ya test 等价 xmake test、覆盖 group；commands.test 实际只运行默认 ya-testing。本轮已用 mock 验证真实转发。
- Python 回归分布在 unittest、脚本自测和独立 runner 中；ci 只显式收录部分，没有统一的脚本回归套件入口。不能因此说“所有 Python 都没测试”。
- ya_gui_write_guard.py 声称用于 pre-commit/CI，当前却未注册。复跑 exit 1，两个命中均为 LinkageFrameworkTest.cpp 的非 GUI TransformComponent::_position，属于已确认的工具误报。应修正规则或退役，不能直接加入 CI。check_empty_guards.py 则是未注册、待判断去留。
- test_web_package.py 是独立 unittest，当前 ci 未收录；bundle --self-test 是另一套测试，不能替它宣称覆盖。RPG runner 还把纯静态 validation 与需 GPU 的用例放在同一个显式不进 ci 的套件里，应按依赖拆分，而非整组排除。
- browser_harness.mjs 默认 marker 仍含 Failed to create window，exit 0 表示观察到指定 marker，不等于产品出帧成功。它的源码明确解释此语义；正式验收必须显式选择成功条件，不能把历史诊断模式当 release gate。

建议：命令展示每个 suite 的用途、依赖、是否构建、是否占桌面及其成功条件；本地 lint 与 ci 调用同一组检查。保留环境未就绪/过期/真回归的区分，在汇总层统一解释，不能把所有失败硬压成同一种红。

### F9：目标产物定位存在多个事实源（P2）

性质：已证实的策略差异；未声称本轮选到了错误二进制。

control.runtime_binary_path 与 bundle._targetfile_for 都解析 xmake show 文本；asset 命令已使用 show --json。workbench_bin 按 debug 优先/mtime 找文件，smoke_runtime 按模式/mtime 扫 build，还未覆盖所有 .exe/自定义 builddir 情形。

另有 SDK 环境漂移：.vscode/launch.json 固定 1.4.341.1，xmake/package/vulkan/xmake.lua 按可用目录从高到低选择，当前本地 1.4.341.1 与 1.4.363.0 的头文件目录共存。未复核当前缓存配置的实际链接版本，不推断已经出现 ABI 错误，但选择策略确实不同。

建议：统一从 XMake 结构化目标查询取得当前配置的产物和环境，保留显式 --runtime-bin 覆盖；不要用“最新文件”替代当前构建配置。调试器消费同一 SDK 选择结果，并继续显式提供 VK_LAYER_PATH，不能靠删除它掩盖环境分裂。

## 退役、迁移与保留清单

| 对象 | 判定 | 下一步 |
| --- | --- | --- |
| run_billboard_test.py | 失效旧入口，子脚本不存在 | 与 isolated runner 合并验收后移除旧入口 |
| 2d-rpg、snake 脚本 | 活的项目测试/工具 | 移到各 Example；保留用例，不复制目录 |
| install_login_item.py | 活的项目工具，TrayMonitor/package.py 有说明引用 | 随 TrayMonitor 迁移 |
| gui_convergence_macos_validation.py | 当前 GUI skill 明确引用，非死脚本 | 保留能力，之后归集成 suite |
| ya_agent_layering_lint.py | 当前 code-review skill 明确引用 | 保留为可发现检查，不以未进 ci 判死 |
| ya_gui_write_guard.py | 未注册且已复现两处非 GUI 误报 | 修正或退役，不直接接 CI |
| check_empty_guards.py | 未统一注册的规则 | 复核语义后接入或退役 |
| test_web_package.py | 活的独立 unittest | 纳入统一回归入口，不被 bundle 自测替代 |
| requirements.txt | Shader 实际读取 | 迁移依赖声明时同步生成链，不能直接删除 |
| render 探针 | 多数是诊断或定点回归 | 区分稳定 suite 与 opt-in probe；未做逐个死亡证明 |

## 推荐结构与约束

保留 Script 名称，避免先制造全仓路径改名。结构与迁移 checkpoint 见 [建议计划](../plan/script-architecture/plan.md)。

- Script/ya_cli：只保留人用命令定义与适配，延续现有 command_table，不另造入口。
- Script/ya_tools：可导入的 environment/build/control/package/checks/testing 能力；按调用需要逐步提取，不预建空壳。
- Script/agent：worktree/锁等内部入口，调用同一公共服务，不再拥有一套专属构建真源。
- Script/diagnostics：性能、RenderDoc、依赖分析与有复用价值的临时探测；与稳定门禁分清成功含义。
- Engine/Test/Integration：引擎/宿主/后端/Web 能力验收与 fixture，薄 runner 调公共工具。
- Example/具体项目/Tests/Automation 与 Tools：项目测试、玩法 driver、内容工具。
- Engine/Shader、Design：保留生成器归属，构建输入/输出与 XMake 依赖关系可追溯。

不引入通用任务 DSL、YAML 工作流框架或动态插件发现。用现有显式 Python 命令表与 suite 定义即可。不会因为两个函数同名就合并不同判据，也不把所有 compare/场景语义塞入通用 utilities。

## 已排除与保留意见

- 独立审计提出“原始项目路径拼写不同导致两把实例锁”，但进一步追踪发现 App::applyProjectDescriptor 会在运行前重写 _ci.projectPath，ProjectDescriptor 读取又使用 weakly_canonical/absolute。不能跳过初始化链就按 AppOptions 的原始赋值判定 bug；该结论不采纳，特殊加载分支仍需另证。
- “record 必然先于端口监听发布”没有得到支持，不据此添加重复就绪机制。
- GUI 宿主与 GameRuntime 的截图原生方法同名但参数不同；这属于产品能力契约，应明确 host/mode 后再设计发现，不在本轮直接合并或改引擎协议。

## 本轮验证与限制

- uv 文档 lint 基线及首次落盘后检查均 exit 0，10 项已有 progress 篇幅债务；git diff --check 通过。
- 全部 145 个已入库 Python 在 3.12 下 AST 解析成功；有一处既有 docstring 非法转义 SyntaxWarning。跨文件完全相同函数（至少 12 行）有 6 组。
- GUI write guard 复跑 exit 1，两处均为非 GUI TransformComponent 写入，按真实误报记录，未改 C++ 或放宽测试让它变绿。
- mock 证实截图被包装为 invoke；start 对端口 0 的活实例正常返回并打印 not drivable。
- 14 个顶层命令的 --help 均解析成功；5 个 control 动作解析成功。
- mock 验证 test 默认仅转发到 ya-testing；control.rpc 与 bridge.rpc_call 各完成 1 次假 socket 往返。未启动实际 TCP 服务、构建器或引擎。
- 旧 Billboard 子脚本存在性检查为 false。
- worktree status 与 coord 已读取；本次只读审查/文档写入未 claim 或创建 worktree。
- 未做新 clone 初始化、Windows/Linux 实机、真实 GPU/浏览器回归、全仓 Python 死代码证明。目录、依赖与风险结论不冒充这些能力验收。
- 只新增本文和建议计划，不移动、不删除脚本，不改 XMake，不提交。

# 脚本架构整理建议

状态：已实施并分类提交；用户于 2026-11-06 授权完整处理审查问题。集成分支 refactor/script-architecture，初始基线 a82bc5e2e，按用户要求rebase到main c28651649；macOS原生、Web成包/120帧浏览器与共享检查结果、跨平台验收限制见 progress.md。

目标：从新检出到可运行有明确路径，脚本按所有者归属，共享控制/构建机制，保留真实验收能力。依据见 [审查报告](../../review/script-architecture-2026-11-05.md)。本文不是新的默认命令规范。

## 已确定的审查方向

1. XMake 是唯一目标图、C++ 依赖、编译参数和增量构建的权威；Python 保留为工作流、打包、控制与验收宿主。
2. 延续根 ya / ya.cmd 与 ya_cli.command_table，不再引入另一入口或任务框架。
3. 先抽共享机制，再迁移调用方和目录；一次删净被替代实现与当前引用，不保留长期转发 stub。
4. MCP / CLI / 项目测试都是控制服务的消费者。生产构建/配置能力不能放在验收脚本里供正式打包反向导入。
5. 项目测试归 Example，引擎能力集成测试归 Engine/Test/Integration，生成器随其所有者。
6. 不以脚本数减少为完成标准，验收是新检出、构建、控制、项目测试和失败路径是否仍可解释、可复现。

## 边界

- 本轮实施 C0–C4：修复确定 bug、抽公共能力、迁移目录并分类提交；不自动合入 main。
- 实施时在持久 worktree 中推进；先检查可复用槽位。共享 main 上已有的在研内容不纳入迁移。
- 保留 GoogleTest 入口与现有 suite 的业务断言，不引入另一套 C++ 测试框架。
- 不调整引擎控制线协议、资产格式或渲染逻辑；有必要改变时单独说明兼容边界与验收。

## 目标职责

| 范围 | 职责与单一权威 |
| --- | --- |
| 根入口与 ya_cli | 参数、help、退出码适配；生产策略下沉到共享服务 |
| ya_tools/environment | Python 依赖组、外部工具探测、SDK/工具链、幂等 setup 与只读 doctor |
| ya_tools/build | XMake 调用、项目根、结构化目标查询、配置租约、调度、build proof |
| ya_tools/control | 单一 RPC、实例选择、Session 所有权与寿命；MCP 为适配器 |
| ya_tools/package | 描述符读取、收集、native/web 打包、验证；不重建 XMake 目标图 |
| ya_tools/checks 与 testing | 可调用检查、现有 Python 自测、suite 编排、进程与证据基础设施 |
| Script/agent | 内部 worktree/锁入口；不得再分裂正式构建和 agent 构建 |
| Engine/Test/Integration | 渲染/GUI/editor/billboard/sprite2d/Web 的能力验收 |
| Example/项目/Tests/Automation | 玩法测试与项目 driver |
| Example/项目/Tools | 项目内容生成、打包辅助、专用安装器 |
| Engine/Shader 与 Design | 原所有者的生成链 |

这些是职责，不要求一开始创建所有目录/类。包只在迁移实际实现时出现。静态规则可保持多个文件，只要用途、入口和共享扫描机制清楚。

目录落点按所有者确定：RPG、Snake 和 GUIWorkbench 的项目场景分别进入各自 Tests/Automation；TrayMonitor 安装器与 RPG UI 内容工具进入各自 Tools；引擎能力验收进入 Engine/Test/Integration，手工 profile/依赖图工具进入 Script/ya_tools/diagnostics。已有名不为“消歧”批量改名，旧物理路径不留转发 stub。

C1–C3 review 后再迁依赖其接口的脚本；不依赖这些服务的手工诊断与专用安装器可先搬迁并验证，但和完整 C4 代码/引用闭包一起提交。普通用户仍从根 ./ya 进入，模块位置与内部 worktree 不进入产品使用流。

## C0：先隔离测试的可写数据

解决：F0；优先于运行现有 RPG 套件和其他迁移。

- 存档验收使用每次运行独占的可写根或临时项目，任何清理只操作自己创建的数据；沿真实加载/保存链验证重定向有效，不假设当前已有可用覆盖参数。
- 不用“备份正常存档→删除→恢复”替代隔离，避免并发游戏期间覆盖真实状态。

验收：预放真实存档哨兵，正常、启动失败、断言失败、中断后逐字节不变；临时存档仍完成新游戏→保存→重启→继续。该能力关闭前不运行会删正常存档的用例。

## C1：新检出的可执行入口闭环

解决：F1、F6、F8 的入口误导部分。

- 统一当前 README、中文入口与初始化 skill 的顺序，移除 Makefile 和旧测试范围说法。
- 根 pyproject / uv.lock 声明工具依赖；保留 .python-version 3.12，图像/Web 能力分组。同步修改 XMake 生成器的依赖环境，预热当前 offline 依赖。
- setup 做必要环境准备与 hook 安装/校验；doctor 解释 uv/XMake/编译器/SDK/可选依赖是否就绪；cfg 专注构建配置。
- hook 与引擎诊断脚本的调用也消费同一 Python 版本选择；不能只有 ./ya 使用 3.12。跨到 RenderDiagnostics 的 C++ 调用点时由其 owner review。
- 入口区分只读 help/doctor 与依赖同步，不能让隐式 uv sync 使 doctor 暗中安装东西。uv 本身的安装是外部前置步骤，明确写出。
- 确认旧 Billboard 入口是否有外部依赖，将剩余独有能力合入保留路径后移除。

验收：干净临时检出与空依赖环境完成文档路径；setup 连跑两次第二次无无谓更新；doctor 不改工作树、不启动网络下载，缺依赖时给可执行提示；帮助列表与真实命令相符；Billboard 保留用例在真实实例通过并无残留。空环境/跨平台未验证时不得写完成。

## C2：控制服务闭环

解决：F4、F5。

- 从已核验实现抽出一份 RPC，合并端口选择；定义请求 framing、超时、错误及结果原值语义。
- control call/mcp 和项目 driver 调共同库，去掉重复 socket 客户端；不将 MCP 放进进程生命周期模块。
- 明确原生 method 与脚本 command 的命名空间，修正截图入口，禁止失败后自动回退。MCP 工具面明确覆盖范围。
- start/attach 共享可驱动判据；已有实例 controlPort=0 时不返回“控制就绪”成功。提供结构化实例结果，代替 stdout 字符串解析。
- 引入拥有/附着语义的 Session：谁创建谁清理，复用别人的实例不得自动 stop；就绪必须核对实例身份。
- isolated runners 迁入该生命周期；有限帧批处理可保留自己的产品模式，共享启动、终止、日志与超时实现。

验收：RPC 分片、EOF、超时、错误、标量/空值响应；CLI 与 MCP 同一命令返回一致；正常退出、启动失败、断言失败、中断、超时后无自有进程残留且不误停他人实例；真实截图与输入注入通过。RPC 实现候选逐个核对迁移，不因相同函数名误删不同语义。

## C3：构建与打包服务闭环

解决：F2、F3、F9。

- 将 Web configure 快照/恢复、工具链查找提至公共生产服务；正式 package 不导入测试/probe。
- 统一原生/Web/agent 构建的机器预算、根目录钉住与证明，保留 XMake 作目标图权威。
- 同一 checkout 的配置租约覆盖 configure → build → 使用产物/打包 → restore；机器槽位只解决机器并发，不代替配置隔离。明确嵌套调用的重入，防止自锁。
- 结构化查询当前目标产物与运行环境，替代散落的文本解析/mtime 扫描；保留显式二进制覆盖。
- .vscode 调试环境消费同一 SDK 选择结果；Vulkan 验收继续显式设置 VK_LAYER_PATH 并确认层实际加载。

验收：普通 build 产生 gate 可读证明；失败/输入在构建时改变不会生成成功证明；gate 自愈不重复平行造流程；Web configure/build/package 每个异常点都恢复原状态；同 checkout 并发请求串行且不会把别人的 configure 覆盖回去；自定义 builddir、平台后缀与嵌套项目命中正确目标；native/Web 真实包运行到规定能力。

## C4：按所有者迁移并统一任务发现

解决：F7、F8 剩余部分。依赖 C2/C3，避免把重复实现原样搬家。

| 当前对象 | 建议位置/归属 |
| --- | --- |
| automation/2d-rpg + ci_rpg_tests | Example/2DRpgPrototype/Tests/Automation |
| automation/greedy-snake | Example/GreedySnake/Tests/Automation |
| install_login_item | Example/TrayMonitor/Tools |
| GUIWorkbench 页面 runner/项目基线 | Example/GUIWorkbench/Tests/Automation |
| render/editor/billboard/sprite2d、GUI 宿主矩阵 | Engine/Test/Integration 下按能力分类 |
| automation/check_* 与 lint/gate | 共享 checks，按用途分组 |
| perf/renderdoc/header 分析 | Script/diagnostics 下按功能归类 |

- 延伸现有命令表和 test 参数，不再新增 suite CLI；建议提供 doctor、lint、test --suite 的可发现能力，具体拼写在实施中保持与已有 test --target/--filter 不冲突。
- 统一 suite 说明和执行映射。本地 lint 与 ci 调同一组检查，不再多处手抄列表；显式标记 GPU/桌面/Web 前提。
- 规则逐条选择保留/退役。gui_convergence 与 layering lint 有当前文档调用，不能当死代码删除；GUI write guard 已证实有两处误报，不能直接加入 CI。
- 统一运行声明版本的语法检查与脚本 unittest（含 test_web_package），不要求双兼容系统 3.9 来掩盖解释器契约。RPG 静态 validation 脱离窗口/GPU 前提，按依赖注册。
- 通用 browser harness 明确区分诊断 marker 和产品验收，产品成功必须对应持续运行/帧证据等已定义能力。
- 同批修复当前 .vscode、hook、技能与代码引用；历史 review/plan 保持历史事实。旧路径不留新的常驻兼容脚本。

验收：迁移前后套件与断言清单逐项对应；RPG/Snake 实际玩法、GUIWorkbench 和引擎集成能力分别通过；路径有空格/从非根目录启动/Windows 入口可用；稳定入口引用无悬空，普通测试不再自行拼 socket 和 shell 启动器；当前文档 lint 与脚本回归通过。

## 执行纪律

每个 checkpoint 以单一能力闭环验收，在同一笔提交纳入代码、验证与计划状态。当前执行状态记录在 progress.md；每条发现须有实现与验证证据，不能把文档写完算成重构完成。不得用新增更多门禁替代责任收敛，也不得为凑脚本减少数量删除未核实的诊断工具。

# 脚本架构整理进度

当前分支：refactor/script-architecture；初始起点 a82bc5e2e，已按用户要求 rebase 到 main=c28651649。C0–C4代码完成、保留6笔分类提交，不自动合入 main；最新验收见文末rebase节。

## 状态

| 阶段 | 状态 | 证据与剩余 |
| --- | --- | --- |
| C0 测试写区隔离 | macOS 原生闭环通过 | 6 项静态回归；真实标题保存/Continue 与 campaign 4 checks 通过，源存档哨兵不变；Windows 未实测 |
| C1 初始化与门禁 | 已整合并提交 | uv.lock + editable 包；doctor 锁版本/checkout 归属；真实 setup 两次 + git submodule status + selftest 通过 |
| C2 控制服务 | 已整合并提交 | 85项控制测试；3条真实GPU业务+正常退出；附着/拒停/端口失败已覆盖 |
| C3 构建/打包 | 原生与Web成包/运行均通过 | rebase后默认unity wasm构建通过；RPG包Chrome运行120帧exit0，12文件逐字节恢复；39项服务回归通过 |
| C4 所有者迁移 | 已整合并提交 | 旧物理路径删除，6个控制模块注册到原检查表；活动引用已更新，历史plan/review不改 |

## 真实验收发现

- 首次 C0 原生启动成功，但旧脚本 ui.query 与当前 game.ui.query 注册不符，真实验收 exit 1；正常存档哨兵保持不变，实例退出。已通知控制 owner 更新其范围内的旧 API 调用，lead 更新两条存档脚本；不引入兼容别名。
- title_screen 保留原有新游戏、存档点与 Continue 断言；campaign_save_resume 直接启动到标题后切专用 selftest 场景，不先走与该断言无关的 UI 进入流程。修正后重跑 job bash-fda4ed0c37104679。
- 原生 runtime 构建 276.584s；RPG 模块构建 3.072s，调度构建整体 exit 0、模块 proof 已生成。release 启动日志 Final Layer Names(0)，本轮不宣称 Vulkan validation 已加载或干净。

## 当前证据

- C0 复制小型 RPG 项目并排除声明 runtimeWrites；原始 Content/Saves 不复制、不备份、不删除。控制目标切到复制后的项目描述符，正常退出及异常均恢复 driver 状态。
- uv run --python 3.12 python Script/automation/2d-rpg/test_save_isolation.py -v：6/6 通过，覆盖成功、异常、KeyboardInterrupt、两入口启动失败、stop 失败、非法写区声明。
- 开工真实复现工作树工具 ensure_view 以 REPO/.git/info/exclude 读 linked worktree 的 .git 文件，已改为主 checkout；真实临时 git 仓测试从 linked worktree 连跑两次只添加一次规则，原 selftest 全通过。此项是初始化链真 bug，另成完整 checkpoint。
- 调度构建 job bash-41083a3082eb4a69 已收取：exit 0，ya-runtime 与 2DRpgPrototype 产物存在，模块 proof 写入。runtime 首次 proof 因构建期间输入变化没有写入；不把过期证明当成功证据。
- C0 真实 desktop 锁内验收 job bash-fda4ed0c37104679：exit 0；title screen 新游戏→Camp→存档点→重启→Continue 恢复 Camp，campaign save/resume 4 checks。外层正常存档哨兵 SHA-256 40aff2e9d2d8922e47afd4648e6967497158785fbd1da870e7110266bf944880，两次流程前后逐字节不变；真实 Example 存档同样未改，三次启动均由 own-project stop 清理。
- 可重跑 6 项静态回归及 title_screen.py / campaign_save_resume.py 的原生入口（后两者在 desktop 锁内）；本轮额外用临时源项目的 256 字节哨兵核对隔离，验证程序在 Saved，仅属现场工件，不是新生产入口。

## 并行归属

- lead：存档隔离、worktree 工具修复、计划与整合，后续目录迁移和能力验收。
- script-control：Script/ya_tools/control、control.py/bridge 与 automation 客户端；不改存档两个业务入口，不移动目录。
- script-build：Script/ya_tools/build、xmake adapter、原有 build/package 调用、wasm 生产提取、proof 与产物定位。
- script-environment：依赖环境、入口/新命令、共享检查与文档、Python 调用契约；commands.py 仅改注册和 gates，与 build 域保持窄 diff。

## C1 整合验收

- Shader codegen 只经 uv 的 frozen/offline/no-download 环境运行；删掉系统 python3 fallback。真实原生 editor closure 已通过统一 ./ya build HelloMaterial --editor（job bash-917e1cd251ae4973），生成链完成且编译/链接成功；此后删 fallback 的等价路径会在下次构建再次验证。

- 集成 worktree 显式 ./ya setup 建立锁定 .venv（json5 0.17.3、numpy 2.5.4、Pillow 12.3.0），./ya doctor 确认来自本 checkout、锁版本一致。help/doctor 不 sync、不下载解释器；实际冷机、Windows 与真实 RenderDoc capture 尚未验证。
- setup 实跑复现旧 heavy-symlink 实现破坏子模块隔离：两个资产子模块变链接，git submodule status exit128。现 lane setup 复用 ya_worktree.materialize_submodules，primary 保留标准 git update；无 heavy/small 兼容分支。集成修复后 ./ya setup 连续两次 exit0，四个子模块保持真实目录/.git文件且 HEAD==gitlink；临时真实仓 selftest 全通过。
- 集成后的 70 项控制包测试、7 组 RPG 静态验证和两条真实保存/Continue 流程通过；这些属于待提交的 C2/C4 整合证据，不把 C1 的提交当成已完成它们。

## 整合 review 与归属

- 已收 C1/C2/C3 初版。确认了公共包与调用方迁移方向，但退回实质缺口：build() 本身未持 checkout lease、缓存未在同进程 configure/restore 后失效、回收 lease 有竞争删除窗口；控制的附着就绪与总请求 deadline、Windows SIGKILL；门禁用 pending 放过必测文件缺席、doctor 未确认 editable 归属与锁版本。
- 合线不保留成员互相更正文档的独立提交；记录折回对应代码 checkpoint。compile-probe 的 debug/release 口径问题按数据 stale/前置区别，禁止自动更新 baseline 伪造通过。CLI 原生方法保留既有 --method，不做无必要开关改名。
- C4 已开始不依赖三域接口的迁移：两条手工诊断归 ya_tools/diagnostics；TrayMonitor 安装器归项目 Tools，全部真实引用已更新。help、真实 Core/Base.h 分析与安装器平台/缺产物分支通过，未触碰用户 login items。诊断实跑还复现把同名目录 memory 当成头文件的问题，已修为只命中文件；其余图分析语义不扩改。
- 资源广播已处理：共享 HEAD c0b7e4d2a 的 Resource 路径干净，原标识符位于正确作用域；已把当前证据回给原发送方，未改或恢复资源线文件。

## 规则

确认的假阳性、未核实的运行风险和真 bug 分开记录。没有 GPU/Windows/Web 实测不得写完成。成员提交由 lead 复核后整合；测试和进度跟对应代码同一提交，不用文档提交伪装重构进展。

- C1 同笔补齐初始化 CLI 接线、只读 doctor、检查表与 suite 发现的源文件闭包；后续 C4 负责物理迁移。Shader uv runner 的前置条件改用 XMake sandbox 的 raise（assert 不在该 sandbox），真实 Web 构建已执行此路径；wasm 另被基线 C++ unity 的 SlotPaths 重定义挡住，异常恢复逐字节通过。

## C3 构建服务 checkpoint

- build() 统一配置租约、机器预算、根目录与proof；结构化目标/SDK、缓存generation与Web状态恢复成为生产能力，正式打包不再反向依赖probe。39项服务回归、13项probe回归与真实原生构建通过。
- 真实Web构建进入wasm编译，但被基线已有PBR/Phong SlotPaths unity重定义挡住；失败后11个原生配置文件逐字节恢复。未把失败Web包记为通过，未改baseline计数。

- Web flags现在只在快照后的事务中应用，configure/build/package三个失败点和成功路径使用真实临时配置验证恢复；非unity实包继续被基线GLBakedShaders.h缺GLenum声明挡住，两次实测均恢复11文件，不扩大本轮到渲染源码。

## C2 控制服务 checkpoint

- 共享RPC/实例/拥有与附着Session；CLI/MCP、RPG/Snake和有限runner消费共同库。85项回归含真实listener先关闭、延迟exit0；启动持完整reader租约，无法停止时保留记录并失败。
- billboard、sprite2d、WidgetTree editor三条原生测试修后exit0，runner同时核对引擎exit_code与未升级信号；control status无存活实例。旧业务PASS但SIGTERM不算退出验收。

## C4 整合验收与限制

- 引擎集成能力归Engine/Test/Integration，RPG/Snake/GUIWorkbench归各Example的Tests/Automation；项目格式工具/安装器归Tools；环境、打包、检查和诊断归ya_tools；MCP为control适配模块。旧路径无转发stub。
- 真bug：machine/single锁stale判断→删除竞态由永久兄弟kernel guard串成原子事务；44项含真实多进程竞争、赢家不可被删、SIGKILL回收。guard只保护登记，不串行两个机器工作槽。
- 真bug：迁移后Package/大小写规则吞掉2个package源文件，已锚为/Package/；capture-scenes门禁覆盖Script/Example/Engine三处，防迁移后判据变空。
- 精度与纪律：204个Python源在最终临时索引下可解析；活动docs lint通过（10条既有文档体量债）；compile-probe保留debug/release身份判据，不更新baseline计数。
- 实际Web失败日志在Engine/Saved/Automation/script-architecture/web-package-v2.log与v3.log。默认unity失败SlotPaths不同类型重定义；显式禁用unity后失败GLBakedShaders.h缺GLenum，两处与a82bc5e2e相比无改动。两次public package后11个原生状态文件均逐字节相同。
- 原生package现把configure→build→collect/smoke置于同一lease；CLI的Web参数在Web快照后消费，--force/--build-arg转交同一build服务。
- 未验证：Windows/Linux执行、真实RenderDoc capture、冷机完整submodule/SDK安装、Web包浏览器运行；release日志无实际validation-layer加载证据，不声明validation干净。
- 最终提交树完整./ya lint：31通过、0stale、0failed、2ENV（56.7s，exit2）；asset-fields缺本树ya-testing，compile-probe拒绝release对debug基线。39项build与85项control均通过；a82bc5e2e..HEAD提交区间门禁exit0。
- ./ya package HelloMaterial --output Engine/Saved/Packages/script-architecture-native --smoke-run实际exit0，runtime与项目模块proof写入，从包目录启动1帧正常exit0。
- 干净tooling导出在UV_OFFLINE=1下help exit0、doctor exit1正确报告缺环境；未创建.venv且文件树逐字节不变。此项只覆盖冷tooling，不冒充完整冷机SDK/submodule安装。
- 显式xmake ya-shader在固定cwd与checkout lease中执行，当前uv-only runner exit0（shader-uv-task.log）；两次错误-P位置只属验收驱动参数错误，未改生产任务。
- 最终实查修复已有配置直接build不发布VSCode envFile：成功build及Web restore统一调用service.publish_debug_env；39项服务回归再跑通过，真实HelloMaterial增量build exit0并刷新proof，生成6行vulkan-debug.env，SDK/ICD/layer均指向配置图选中的1.4.363.0。

## Rebase main 后的能力复核

- 用户授权rebase；基线固定c28651649，rebase前tip为12b0ca2e5（refs/backup/script-architecture/pre-main-rebase-12b0ca2e5保留）。6笔完整重放；唯一文本冲突是package test，保留main的新manifest/拒绝source-model语义，删除main已退休trace的旧断言。
- 真bug闭包：main的368241ba4删了底层trace，CLI仍接受/转交旧参数；现一并移除opened-paths/trace/trace-frames及重复trace执行器，旧参数在触碰输出前exit2。Web run同package只在配置快照内应用参数，两入口成功与三个失败阶段都核对原生字节与SDK env。
- 默认wasm原始阻挡SlotPaths由main 604a2162c解决；本轮2DRpgPrototype完整unity构建125.25s，wasm proof写入，静态42 JSON审计通过，成包exit0。不需要绕过unity；非unity的旧GLenum路径未另测，不能声称已修。
- 真bug实测：恢复后额外publish_debug_env查询XMake会改cache/history；改为将派生vulkan-debug.env纳入ConfigureState，同事务捕获、移除/恢复，不在restore后查询图。最终真实public package exit0，12文件逐字节相同、changed=[]（rebase-web-result.json）。
- Browser harness迁移时root少上一级，现定位仓库根；支持模板现有?frames参数，把本地文件检查与HTTP查询分离。Chrome实跑index.html?frames=120，120帧后reason=app-requested-close、engine exited0、harness exit0；截图与summary在rebase-web-browser-final。第一次未指定frames的持续运行按预算timeout，不能冒充shutdown通过。
- 真bug判据精度：capture-scenes把共享package依赖扫描测试里的Title.scene引用误判为世界截图；扫描范围收为两类真实owner（Engine/Test/Integration和Example/*/Tests/Automation）。临时正反例验证：两类owner含UI必失败、package引用不触发、删UI后通过；真实4场景通过。
- 新原生HelloMaterial闭包编译/链接exit0；显式HelloMaterial.scene编辑器通过共享Session截图，正常quit/engine exit0。可见中央洋红占位与部分白材质；backpack diffuse/normal/specular均Async texture ready（4096x4096），没有package拒读日志，两处source项目祖先均无manifest。P0的“manifest挡住全部贴图”假设缺乏证据；不把启动exit0说成材质画面健康。
- 最终./ya lint完整复跑：31PASS、0STALE、0FAIL、2ENV（63.4s），包括39项build、85项control、44项锁、12项package。两ENV仍为缺本树ya-testing、release编译库不匹配debug probe基线；不改baseline计数。原生package再验也exit0，22 JSON静态审计通过、从包目录启动1帧exit0。Windows/Linux、真实RenderDoc、完整冷机安装与validation-layer证据未补，不扩大本次到渲染资产语义修复。
- 旧基线对照完成：retained script-build检出暂切完整12b0ca2e5（不含main那11笔），uv离线sync后重建HelloMaterial和editor，固定同一HelloMaterial.scene与初始相机，预热截图frame61，正常quit/engine exit0。与rebase后frame62、同为1611×994的截图对比，中央洋红棋盘和白材质同样存在；只证明这组视口症状早于新manifest规则，未单独覆盖用户Inspector所选对象缩略图，不宣称全部P0已归因或已修。证据为script-build的old-material-viewport.png与本线rebase-material-viewport.png；测试后恢复donor分支、保留所有产物。

## Rebase 完成与单一启动入口整合

- 6 笔全部重放到 6b1a5d987（旧基线 c28651649，rebase 前 tip 53a5701df 由 refs/backup/script-architecture/pre-rebase-6b1a5d987 保留）。冲突全部按“目录已迁移 + main 语义留下”处理：结构文件取本线，main 的启动器/资产锁/probe 推迟到整合步骤搬进新包。
- 设计判断：main 的 `ya_cli/launch.py` 放进 `Script/ya_tools/launch.py`。依赖方向是 ya_cli → ya_tools，反向会让共享包依赖 CLI；门禁、路径与探针同层，launch 与它们同包才不自相矛盾。
- 单一入口落地为真实能力而非清单：58 个生产调用点改走 run/spawn/probe/capture/sample，`check_launch_record.py` 迁到 `Script/ya_tools/checks/` 并成为第 34 行门禁（扫描 Script/ 与 Design/，测试模块按名排除）。`launch.sample` 用于内存/负载轮询，被记录的是结论不是采样命令。
- 真 bug（继承自 main 的语义迁移）：`proof.py` 里 main 的 `sys.path.insert + from ya_cli import launch` 被重命名合并带进包内，`import sys` 缺失使 build 服务在导入期即崩；改为 `from ya_tools import launch`。同类还有 control/session 的 `launch` 形参遮蔽模块名（引擎子进程改走 `process_launcher.spawn`），以及 checks 在 `text=True` 下仍 `.decode()` 的 3 处。
- 修复后 `./ya ci --group gates`：34 行中 32 PASS、0 STALE、0 FAIL、2 ENV（82.0s，exit 2 仅因 ENV）；包括 39 项 build、34 项 control-session、12 项 package。两 ENV 仍是缺本树 ya-testing 与 release/debug 编译库身份，未动 baseline。提交区间门禁同样通过。
- false red 修正（main 侧继承）：影子重构把七个调用点收进 `directionalSlackWorld()` 后，shader lint 仍要求内层 `directionalDepthSlackWorld(`，三条路径因此被判“未用共享法则”。判据改成公开门面后 60 个 shader 0 violation；没有改任何 shader。
- 未完成：Windows/Linux 执行、真实 RenderDoc capture、冷机 SDK 安装、validation-layer 证据仍未补；P0 洋红/白材质既未修也未归因到本线。

### 重放遗漏审计（冲突取本线侧的代价）

- 审计方法：对 main 自旧基线改过的每个文件取 `git diff c28651649 main -- <path>`，逐条确认语义是否在合并树里存在，而不是只看冲突是否消失。发现两处 main 能力被“取本线”整文件覆盖掉：`asset cook/verify` 子命令（a2404bd1d）与打包资产策略重写（`_packing_policy` 读 ya-deps `--asset-types`、`.glb` 可发、`.gltf/.bin` 需转 `.glb`、`Derived/` 引用拒收、目录兜底删除）。
- 真 bug（rebase 引入）：旧策略把 `.glb` 也列为“本构建读不了”，而 cook 写的正是 `.glb`；两者同时存在时任何打包模型都不可能通过。CLI 侧的 cook/verify 缺失还让 `_ci_asset_lock` 指向一个不存在的子命令。
- 修复后 `_packing_policy()` 实测返回 `((.dae .fbx .mtl .obj .ply .stl), (.bin .gltf))`，即真的读到引擎注册表而不是内置兜底；`ya-deps` 需要 checkout 环境（Vulkan loader）才能打印，直接跑会 SIGABRT，因此按 workspace.child_env() 启动。
- package 回归 14 项通过（含新增的 `.glb` 可发、`.gltf` 拒收、`Derived/` 拒收三条）；迁移时把断言的 allow 集从仓库相对路径改为项目相对路径，与 main 的 closure 语义一致。

### 语义等价审计：main 的能力 vs 本线「入口聚合 + 整理」

- 方法：main 自旧基线改过 156 个文件，逐个取 `git diff c28651649 main -- <path>`，只看非 launcher 行，再在本线对应文件里找同一语义；不靠「冲突消失了」判断。
- `Script/ya_cli/launch.py` → `Script/ya_tools/launch.py` 是纯搬移：diff 只剩 `WORKSPACE_ROOT` → `REPO_ROOT` 一处常量改名。
- 13 个被 main 改过的文件（agent/*、perf/*、renderdoc/*、setup_*、check_*、gui_*、capability_gate、install_login_item、ci_rpg_tests）main 只做了 launcher/import 替换，本线对应位置语义等价；wasm 的 `EMSDK_PYTHON`、control 的 `<stem>.instance.json` 记录格式、CI cells 内容均对齐（仅路径改名）。
- 发现并补回 2 处 main 能力遗漏：① docs lint 的 `.agents/proposal/` 扫描（main 新增，本线缺失；补上后立刻抓出 proposal 里两处 `Script/ya_bundle_tool.py` 死路径）；② launcher 门禁范围随目录迁移缩小，main 覆盖的 billboard/wasm harness 不再受检，3 个文件仍用裸 subprocess。
- 边界：main 的 `Script/automation/{render,sprite2d,editor}` 本来就不在门禁内，迁移到 `Engine/Test/Integration/` 后同样排除——整理不应顺手扩大策略。
- 复验：launcher 门禁 84 个工具；docs lint 0 violation（10 条已知 debt）；34 行门禁 32 PASS / 0 FAIL / 2 ENV。

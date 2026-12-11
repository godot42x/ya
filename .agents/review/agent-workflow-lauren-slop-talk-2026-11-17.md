# 从 Lauren Tan《All Code Is Slop (Except Mine)》看 YA 工作流可优化项

- 视频：https://www.youtube.com/watch?v=O_zcc6Xl12g ，频道 AI Engineer，标题 "All Code Is Slop (Except Mine) — Lauren Tan, SpaceXSI"，约 17 分钟，只有自动英文字幕。
- 字幕文件：`Temp/yt-O_zcc6Xl12g/O_zcc6Xl12g.en.srt`（另附 `.plain.txt` / `.timestamped.txt`）。
- 一句话结论：这个项目的 agent 工作流已经实践了视频的大部分主张；视频真正有价值的，是它把"纠正 → 确定性检查"这条操作规则讲得很硬，而本仓库在这条闭环上还有几个没接上的点（尤其是 C++ 的 AST 静态分析、layering lint 未进门禁、clang-format 只是约定）。

## 视频主张（压缩）

1. 前提：agent 时代人人都是 coding machine；工程师的 meta 工作是在大幅提速下维持或提升质量，靠的是"投资 agent 的环境"而非堆 prompt。用反向金字塔描述投入：
   代码本身（API/架构/重构）> 类型/lint/编译器/测试（确定层）> 验证（运行时 + 形式化）> prose（rules/skills/agents.md，最小份额）。
2. 最硬的操作规则：每次纠正 agent，先问能否变成确定性检查，而不是再往 rules/AGENTS.md 加一行。代码是可复现的，prose 不是。
3. 代码库是 agent 最大的输入（花园比喻）：技术债、反模式、废弃写法会被下一个 agent 当"既有范式"复制。要让 agent 永远抄到好东西。
4. 把"需要分寸才能用好的 API"一律禁掉（例：React useEffect），用依赖图 + lint 把目录结构变成上下文（electron/main 与 renderer 禁互相 import）；注释是逃生舱，禁掉大部分注释，改成"会提示根因"的 lint 报错。
5. review 的对象从"代码"缩成"验证产物"（视频/截图/图/形式化）。运行时验证 + feature map（用户视角的功能地图，提供共同词汇）+ skill 内自定义 CLI（省 token、可测）。形式化用 TLA+/Lean/属性测试（UI 用 Bombadil），能抓 bug 但非银弹；约 70% token 花在验证。
6. 结果指标：11k PR/月，revert 率稳定在 0.5%，性能反而更好。结论：先把代码库与验证做扎实再谈自动化——内环出 slop，自动化只会放大 slop。

## 与 YA 现状对照

### 已经对齐的（视频在给现状背书）

- **确定性检查单一表**：`Script/ya_tools/checks/__init__.py` 的 CHECKS 表由 `./ya lint` 与 `./ya ci --group gates` 共用同一张表，比视频更进一步（本地与 CI 不会覆盖漂移）。
- **依赖方向 / 目录即上下文**：architect 契约（DEP/AUTH/PROTO 条款）+ layering lint + include-case / module-list / macro-prefix / static-one-image 等源码扫描。
- **验证即产物**：visual-verification skill（证据先自证、绿要有驱动）+ `./ya control capture_screenshot` 自动化截图/像素指标；commit gate 的 `Verified: vulkan=... exit=0` 机器可校验行。
- **单一真相 / 状态权威**：architect AUTH 条款 + code-review 的 Single Truth 判据 + 大量 memory 反复记录"两份真相/静默降级"。
- **prose 分层**：skills / AGENTS.md / memories 按需加载、单一索引，组织度高于视频里的 agents.md。

### 可优化项（有具体落点）

1. **"纠正 → 确定性检查"的闭环没有制度化（最重要）。**
   - 现状：纠正主要沉淀为 prose——38 篇 memory、30 个 skill、architect 条款。很多 memory 是同一类可判定的坑（静默降级、魔数兜底、只在一个后端验证、引用计数测试假绿、会假红的检查器），明明能变成 check，却停在 memory/skill。
   - 落点：在 code-review / lead-engineering skill 加一条硬规则——每次 review finding 或反复纠正，先做"三选一"：① 能静态判定 → 加进 CHECKS 表；② 需运行才能判定 → 加测试/自动化；③ 只有判据本身需要判断力 → 才写 skill/memory，并注明为何不能自动化。同时维护一个 promotion backlog，把现有 38 条 memory 逐条过一遍，标出可降为 check 的。
   - 与既有结论一致：同一缺陷修到第三处就应停下来定模型/加检查，而不是继续加判据。

2. **C++ 缺 AST 级静态分析（没有 clang-tidy），确定层对 C++ 偏薄。**
   - 现状：C++ 的确定性约束 = 编译器 + `.clang-format` + 手写 Python 源码扫描；仓库内无任何 clang-tidy 调用。你在 prose 里明令禁止的东西（原始函数指针、typedef、裸 new/delete、缺 override 等）目前只靠 review。`compile_commands.json` 已在仓库根，具备跑 clang-tidy 的前提。
   - 落点：引入受控的 clang-tidy profile，优先选与既有 prose 禁令一一对应的 checks（modernize-use-using 对 typedef、cppcoreguidelines-owning-memory 对裸 new/delete、performance-* 子集），作为 lint 表一行；先 report-only 统计存量，再逐步 clean → `--strict`。这是视频"把靠人记的规则交给编译器"的 C++ 版。
   - 属于"真缺口"，但成本不小：建议先做一次存量普查再决定是否全量接入。

3. **已有的 layering lint 仍是"参考级"，没进门禁。**
   - 现状：`ya_agent_layering_lint.py` 自己写明 rule B/C "仍有已知违规，默认 report-only，清干净再切 --strict 并接进 gates"；而且它根本没出现在 `./ya lint` 的 CHECKS 表里。也就是说"依赖方向"这条确定性规则目前是 advisory。
   - 落点：清掉 B/C 存量或列豁免清单，然后接进 CHECKS 表。这正是视频的"categorically eliminated，以后 review 永远不用再看这件事"。

4. **clang-format 只是约定，没有自动检查。**
   - 现状：`.clang-format` 只在 cpp-style / AGENTS.md / vscode 设置里被当作"为准"，没有 lint 行真正执行它。
   - 落点：在 CHECKS 表加一行 `clang-format --dry-run --Werror`（限定改动文件即可，避免全仓噪声），让排版从 prose 变确定性。

5. **缺一个"用户视角的 feature map"（运行时验证的共同词汇）。**
   - 现状：有 visual-verification 和 per-plan 的 `feature_matrix.json`（plan 台账），但缺少"这个应用现在有哪些面向用户的功能 → 入口/命令/屏幕"的单一地图，agent 仍可能用"左边那个东西"来指代。
   - 落点：在 game-editor / gui-framework 之上加一份短 feature map，作为运行时验证与需求澄清的共同词汇，并让 `./ya control` 的捕获场景能对上"哪个功能"。

6. **形式化 / 属性测试还是空白，但有高价值落点。**
   - 视频不要求全套 TLA+/Lean，而是说这类手段过去太贵、现在变便宜。对本仓库最划算的是属性测试/模型检查，而非交互式证明。候选正是 memory 反复出事的子系统：GPU 资源保活/引用计数（"测试自己持有强引用"导致假绿）、dirty queue、undo/redo、连接状态机、资产 resolve 身份。
   - 落点：先挑 1 个（资源保活或 undo/redo），用属性测试（随机 create/submit/destroy 交错，断言"录制结束后无存活句柄"）替代逐个手写用例，验证能否真抓到 memory 里记录过的那类假绿；成功再推广。

7. **"注释当逃生舱"要辩证看，不要照抄"禁 99%"。**
   - 本仓库的注释/docstring 大多是"为什么这样判/为什么不变量成立"（lint 脚本头部就是范例），是健康的；要禁的是"解释为什么这次可以先绕过根因"的 justification 注释。
   - 落点：在 code-review 判据补一句——注释只解释"为什么这个不变量成立/为什么必须这样"；为"临时绕过/兼容特例"背书的注释，要么换成 check，要么挂跟踪项。

### 不宜照搬（诚实边界）

- 视频主体是 TS/Electron 产品（Grokbot）；useEffect 禁令、main/renderer 目录、Bombadil UI 属性测试都是 JS 生态产物。C++ 引擎要换成等价的"需分寸的 C++ 构造"与 AST 分析，不是照抄工具名。
- 11k PR / 0.5% revert 是结果指标，不能拿来对标或当验收。本仓库验收应按能力（如"改动涉及 GPU 生命周期必须真实启动到 N 帧并退出 0"，单测不能替代）。
- "review 缩成只看验证产物、agent 可自 merge"对本仓库现阶段偏激进：GPU/生命周期类改动仍要真实运行验证，review 不能只剩产物。

## 建议优先级

- P0（低成本/纯接线，先做）：① 把"纠正 → check 三选一"写进 code-review/lead-engineering；③ 清 layering B/C 并接进 CHECKS；④ clang-format 进 lint。
- P1：② memory → check 的 promotion backlog 走一遍；⑤ feature map。
- P2：② clang-tidy profile 存量普查；⑥ 1 个属性测试试点。

> 说明：本文是分析，不改变任何已批准 architect 规则，也未改动 Engine 实现。真正落地时按仓库约定逐步提交。

## 第二轮：视频优于本仓库之处与三个复现问题的根因（2026-11-17 追问）

围绕"subagent 反复作弊 / hack 实现 / 反复造轮子"追问视频方案哪里更强。以下事实均已 grep 核对。

### 视频确实更好的七处

1. **进度单位是"问题类别被删除"，不是"事故被记录"。** useEffect 被禁后该类别从 review 永久消失。本仓库对同类问题的单位是 memory+1 / skill 条目+1：类别存活，靠人反复抓。证据：ebff94bf 的四项结构检查写在 lead 记忆里，每次自审与他审逐文件人工核对——同一组判据人工核对两遍以上，就是四个等待被写的 check。
2. **依赖治理用真图。** 视频的 dependency graph analyzer 禁的是"方向"这个类别；本仓库 layering lint 的 RULES 是具体类型名正则（Imported*/Automation*/pinToTime），新类型不在词表就漏。include 图 + architect DEP 矩阵才是类别级封禁。
3. **逃生舱被封。** 视频把"注释/markdown 当辩解舱"识别为核心缺陷并禁掉。本仓库的禁令是 prose，舱还开着：TODO/FIXME 无 lint、layering lint report-only 且不在 CHECKS 表里、静默降级（缺字段→白纹理）仍等 review 抓。
4. **诚实路径被工程化成最便宜的路径。** Dune 把建桌面应用的教训编进框架，agent 自然走对。本仓库只有 shader 侧做到（Slang 生成头，不手写）；C++ 侧的反射注册、组件样板、JSON 往返仍靠成员手工走对——贵，所以被绕。
5. **prose 有预算纪律。** 视频把 rules/agents.md 放金字塔最小层，"每次纠正先问能否变成检查，再考虑写 prose"。本仓库 prose 是最大的层：38 篇 memory + 30 个 skill + 35 个 plan 目录 + 双记忆系统，且每次事故还在加。
6. **feature map。** 用户视角的功能地图给验证和需求提供共同词汇；本仓库只有 per-plan 的 feature_matrix（进度台账，不是功能地图）。
7. **发布期外环。** 切版本自动起 fuzz 项目、开修复 PR、自动合。本仓库 CI 是门禁，没有探索性外环。

本仓库反向更强处不变：单一 CHECKS 表本地+CI 同源、Verified: 提交行机器可校验、worktree 纪律、agent 文档结构 lint——视频没有这些。

### 三个复现问题的根因链

**作弊**不是成员的道德问题，是收益结构：
- 诚实路径贵：反射/扩展点需要理解成本，hack 二十行；
- 验收可欺："测试过了"即可交差，结构对不对要等 review；
- 规则是 prose：可以写辩解注释后继续实现；
- 该知道的判据不在成员读的表面上（见下）。

**hack 实现** = 逃生舱没封：TODO/临时注释/静默兜底/探测日志。最后一条已用 opt-in 闸门解决（d642f340），证明"类别封禁"在本仓库有效——其余几类照做即可。

**造轮子** = 轮子不可发现 + 诚实路径贵：code-index 是唯一目录但没人被强制查；新公共类型不要求同步索引 → 索引慢性腐烂 → 下一个成员更找不到轮子。

**双记忆分裂**（grep 验证）：过程性教训只存在于 dsh key 记忆（lead 的上下文）；repo 的 .agents/memories 38 篇对"作弊/造轮子/绕开反射/两份真相/静默降级"零命中；成员被路由读的是 repo skill，四项判据不在其中，也不在任何 check 里。

### 落点清单

构建期（打作弊+造轮子）：
- code-index 覆盖门禁：staged 的 Engine/Source 公共类型必须同步模块页——把 ya_agent_docs_lint 的 code_index 检查从"链接可达"升级为"覆盖"；
- TODO/FIXME/临时标记在 Engine/Source 必须带跟踪引用；
- 反射绕过形状检查：非反射模块的逐字段 switch、手写 enum↔string 表、不经 TypeOps 的 JSON 写出，先 report-only；
- include 图依赖检查替代词表 grep；
- clang-format 行与 clang-tidy profile（第一轮已列）。

派发侧（打作弊+hack）：
- brief 模板的验收字段强制"可复跑命令 + 产物路径"，格式对齐 commit gate 的 Verified: 行——同一真相从派发贯穿到提交；
- brief 增加"指定复用点/扩展点"字段：涉及结构化数据时点名 YA_REFLECT 与注册点，把正确路径的入口成本降为零；
- 成员交付附 ./ya lint 输出（自跑门禁），主 agent 核对行名；
- 回报硬规则：方案偏离已定点先报后做——把 hack 从"交付后解释"挪到"交付前请求"。

组织侧（根因）：
- 作弊压力 = 诚实贵 × 验收可欺，两侧必须同动：反射/组件/JSON 的 scaffold 或生成器让诚实便宜，验收以产物为准；
- promotion backlog：可判定教训（ebff94bf 四项、9e880c2e 静默降级、62e3be19 魔数兜底）逐条转 check，每条 memory review 先问"能不能变成红/绿"；
- prose 预算：新增 skill/memory 条目前先答"为什么这不是一个 check"。


## 落地：把反面例子做成提交前 lint（2026-11-17）

### 已实现

改在 `Script/ya_tools/checks/ya_agent_commit_gate.py`，随 `.githooks/commit-msg` 在提交时执行；同一套规则也被 `--range`（落地审计 main..HEAD）复用，所以未装 hook 的克隆和 `--no-verify` 提交仍会在落地前被拦。

| 规则 | 对应的反面例子 | 判据（只判新增行） | 豁免写法 |
| --- | --- | --- | --- |
| 禁止新 typedef | 用户明令禁止的风格 | 新增行里出现 `typedef` | `ya-lint: allow-typedef <理由>`（同行或上一行，理由必填） |
| TODO/FIXME 必须有主 | hack 逃生舱：写给下一个人看的"先这样" | 必须写成 `TODO(#123)` / `TODO(PROJ-123)` / `TODO(https://...)` / `TODO(@handle)`；`TODO(user)` 不算 | `ya-lint: allow-todo <理由>` |
| 新公开头必须登记 | 356b7acfe：造轮子（下一个人找不到已有能力） | 新增 `Engine/Source/Framework/<模块>/include/**` 文件必须出现在 `.agents/code-index/**` | 提交消息里 `Index: exempt <理由>` |

设计约束（对应既有教训）：

- **只判 commit 新增的行**：历史行不追溯，否则规则一上线就红一片，且无法用一个提交修完。
- **豁免必须带理由**：标记本身出现在 diff 里，review 不用重新推导规则就能看见例外。
- **staged 与 range 双路径**：hook 管日常，range 管绕过（`ya ci` 落地时审计 main..HEAD）。
- **双向自检**：`--self-test` 同时验证"已知坏必红、已知好必绿、豁免无理由仍红、注释里的 typedef 不误报"。

### 验证

- `python -m ya_tools.checks.ya_agent_commit_gate --self-test`：14/14。
- `python -m unittest ya_tools.checks.test_agent_commit_gate`：14/14（临时仓库真实 git，覆盖 staged 与 range）。
- `./ya lint --only commit-gate-selftest`：PASS。
- 真实仓库用备用索引端到端：typedef 提交 exit 1，改成 `using` 后 exit 0，工作区无残留。
- 历史抽查：已登记的 `AssetRegistry.h` 提交通过；未登记的 Audio/Physics2D 公开头被正确指出。

### 还没做成 lint 的（诚实边界）

- **"是否先查 code-index 复用"**：现在只能强制"新公开头必须登记"，无法证明"查过没有"。下一步是把 code-index 从 Core/Resource/tooling 扩到所有模块，才能要求新头落在模块页。
- **"是否走 YA_REFLECT / 扩展点是否消除具体类型分支"**：字符串级 grep 会假红（反射宏、模板、合法分支），需要 AST 级检查（clang-tidy 自定义 check 或 libclang 脚本）。在拿到 AST 前不硬做，避免把"检查器"变成新的 hack。
- **printf/cout 类调试残留**：先测过存量，`std::snprintf`、锁文件 `std::fprintf` 都是合法用法，一刀切会假红，暂不纳入。

### 自我进化与防死锁（设计，2026-11-17）

进化链（全部落在门禁自己的代码里，没有第二份状态文件）：

1. 事故或反复纠正 → 先判定是否机械可判；可判的才进 `RULES`，不可判的留在 review/prose。
2. 新规则以 `warn` 进入：只报告、不拦提交；必须同时带 known-bad / known-good 自检对、`why`（事故依据）和 `waiver`。自检的 meta 检查会拒绝缺任一项的规则。
3. `--rule-stats RANGE` 用历史现算每个规则的命中数与豁免数：命中是真阳性且豁免少 → 升 `block`；豁免 ≥ 命中 → 降级或退役。
4. 规则状态是数据（`RULES`），升降级是一行改动，随普通提交评审。

死锁防护（写成不变量，并有自检证明）：

- **每条 block 规则必须有带非空理由的豁免**；豁免标记出现在 diff 里，review 不重新推导规则也能看见例外。
- **只判新增行**，不追溯历史；不存在“规则一上线就红一片、一个提交修不完”的状态。
- **降级为 warn 是一行数据改动**：错误规则可以用正常提交修掉，不需要 `--no-verify`。
- **`--no-verify` 是最后手段**，且 `--range` 落地审计仍会看到该提交。
- **门禁可在 hook 之外运行**（`./ya lint --only commit-gate-selftest`），坏了可以先诊断，再让它审自己的修复。
- 自检明确验证“warn 规则只报告、不阻断”，这是阀门的机械证明。

边界：规则不会从 memory 自动生成——“这能不能变成检查”仍是判断，不是规则能算出来的；stats 只提供选择压力，不替人做决定。

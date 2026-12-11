# 跨模型接班记录

本文件是可执行的接班入口，更新于 2026-11-09 第二批最终验收后（Asia/Shanghai）。目标与契约以同目录 plan.md、contracts.md、decision-log.md 为准；本文件只记录当前现场，不代表能力已完成。

## 任务与不可破坏的边界

- 用户授权：从共同祖先 039570590228cb9f3df35fc00e6334e67c5d77e7，在 new-main 选择恢复非资产/材质能力；每 5–10 笔源提交统一验收；可 squash、重排、删除垃圾；资产/材质就地重构；全量完成后才替换 main。原目标仍有效，不能将首批 RPG 恢复当作整项完成。
- 唯一写入工作线：/private/tmp/ya-material-baseline-039，分支 new-main；bootstrap = 0b5650ba627152ca613913583256a7e0f9addf9e，parent = 039570590228cb9f3df35fc00e6334e67c5d77e7；其上首个 RPG 能力 checkpoint 与本次记录一起提交，当前 tip 用 git rev-parse HEAD 核对。审核折入前的 tip 67e83b5914071f8714f6e1a04d16c4e10ac20ecc 有独立备份。
- /Users/mark/1/craft/ya 是共享 main，含他人的长期 WIP；只能读，禁止在那里 reset/restore/stash/commit。
- 原 main tip：6b1a5d987c3eb321fac75e99aa43c649f194c6ca。备份 refs/backup/material-rebuild-pre-rewind-20261109 和 refs/backup/material-rebuild-baseline-20261109 均已存在。
- 先检查 git rev-parse HEAD、git status --short、git diff --cached --stat。审核折入前真实 index 含恢复的 RPG/raw-control patch、磁盘有后续精确编辑；折入后用 read-tree 同步新 bootstrap 索引，RPG 最终改动仍完整留在磁盘而变为 unstaged/untracked。旧 index 与 binary patch 已耐久备份。不能裸 commit，也不能 restore。
- 提交必须临时索引、显式文件路径；CAS 改自己的 ref，之后 read-tree HEAD 同步真实索引。审核工具应折入自己的 bootstrap tip，RPG 功能另成单一可验收 checkpoint。禁止 add -A 或单开台账修正提交。
- Python 一律 uv + Python 3.12；构建一律 Script/agent/ya_build.py，一次一个 target。机器 16 GB，不并行重型构建。截图/输入一律 ./ya control。
- 子模块是 Git linked worktree，index gitlink 为权威；不能目录链接、复制或 skip-worktree。Slang/配置为 shader 真源，Generated 不手改。

## 已提交基线与真实验证结果

- bootstrap 包含 ./ya 入口、build/machine 锁、子模块与共享缓存所有权修复、docs linter；来源 498dbfa39255、35c76e6b39f9（部分）、1a63da7f0772（部分）、faed8efb0c11（部分），以及本线必要实现。
- 两次 ./ya cfg exit 0，六个 gitlink 与 index 一致；setup_submodules_test.py 真实 Git 集成 5/5，锁自检通过。
- 基线 ya-runtime 构建 341.813 秒、ya-testing/HelloMaterial 构建均 exit 0。
- 基线完整测试 1788/1788 passed、无 skipped、13.590 秒；另有原有 4 disabled 未运行。最初 SDL surface 失败由显式 MoltenVK ICD 消除。证据 /tmp/ya-new-main-test-icd-p0.log。恢复 RPG 后已重新完整执行 1788/1788 passed、12.211 秒、exit 0，证据 /tmp/ya-new-main-test-rpg1.log。
- HelloMaterial 显式加载 VK_LAYER_KHRONOS_validation，运行到 frame 30 并 exit 0；但 descriptor storage-buffer usage/pool 与 submit semaphore VUID 仍在，不能称 validation passed。证据 /tmp/ya-new-main-vulkan-p0.log。
- docs lint 仍有 18 条旧索引/链接违规和 2 条预算警告，未通过。证据 /tmp/ya-new-main-docs-p0.log。
- P1–P7 尚未实现；旧 tip 中 AssetRef/AssetDependencyScanner 的存在不能算作新线已有能力。asset-pipeline 契约尚未恢复，需要在对应实现 checkpoint 一起恢复。

## 审核器现场（已交付，未提交）

审核器与报告随 bootstrap 折入；工具交付路径：

- Script/agent/ya_history_replay.py
- Script/agent/ya_history_replay_test.py
- .agents/plan/material-framework/history-replay-manifest.json

history-auditor 已完成 task-1 rev3；在用户要求换模型可接班后，已独立只读核验本交接入口与24条证据路径。task-2 现已完成（rev3）：仅写 .agents/plan/rpg-prototype/，五个文档保留有效设计、折叠重复todo/checklist、明确旧测试声称不是真实验收。Lead 已接管并核对交付。Lead 独立复跑后为 128/128 passed（增加 HelloMaterial scene 人工分类用例）；日志 /tmp/ya-new-main-history-check.log。843 个提交现为 631 replay-candidate、109 manual-review、102 fold-docs、1 bootstrap-source、drop=0。79 组建议批次不是执行队列。849 条真实 Git argv 保存在报告；不支持的输入明确拒绝；无临时旧 manifest 或不可达自造 commit 依赖。--compare 为显式可选输入。已选取的 raw-control hunks 尚需在实际 RPG checkpoint 的恢复记录中登记，不可将整个 c29de428f 声称恢复。

复核（只读；--no-write 避免覆盖报告）：

```sh
UV_CACHE_DIR=/tmp/ya-new-main-uv-cache uv run --python 3.12 python Script/agent/ya_history_replay.py --check --no-write
UV_CACHE_DIR=/tmp/ya-new-main-uv-cache uv run --python 3.12 python Script/agent/ya_history_replay_test.py
```

progress.md 的旧统计、当前实现归属等修正与审核工具、交接入口一起折入 bootstrap。不要运行 /tmp/ya-commit-bootstrap.py：它期待已经过期的 f813 tip。

## 首批恢复现场（已完成验收，与本记录一起形成独立 RPG checkpoint）

逐笔按顺序恢复了以下八笔，暂排除 .agent 历史档案噪声：

1. 189adae8fdbc：F1 营地、Kenney CC0 素材与生成器。
2. 05c045c8b0cb：T1 棋盘/速度回合。
3. 284cdba00531：T2 可达范围/移动。
4. 3e5a9e3ae9fb：T3 攻击技能/伤害/血条。
5. 4a1623ba27f4：T4 敌方 AI。
6. 5ee39c0a5ffc：M1 营地—战斗—返回。
7. 460199cf8775：WT1 世界文字（六个引擎文件）。
8. 82fc608b68a4：UB1 战斗 HUD（最终消除 digits.png 与临时生成器）。

- /tmp/ya-replay-rpg-batch.py 已成功执行，不可重跑；它会再次应用同一批 patch。
- 又挑入 c29de428f546f8227f8a184dcf663b672f43c26f 的 Script/ya_cli/control.py 与 Script/ya_mcp_bridge.py 两条 raw-RPC CLI patch；没有恢复该提交的 wheel/ui.find 引擎改动。
- 真 bug：旧验收调用已删除的 Script/ya.py；已换 ./ya（Windows ya.cmd）。八个新增 probe 重复的 start/socket 函数已删除，统一复用 rpg_control._ya/start/call；call 增加 raw 选项，截图走 ./ya control call --method，保留脚本命令默认 invoke。
- rpg_control.py 和 painter_order_visual.py 入口也已更新。不要再添加原始 socket 实现来掩盖 CLI 缺口。
- 首批 ya-runtime、ya-testing、2DRpgPrototype 三个 target 串行构建全部 exit 0；日志 /tmp/ya-new-main-build-runtime-rpg1.log、/tmp/ya-new-main-build-testing-rpg1.log、/tmp/ya-new-main-build-rpg1.log。恢复后完整 C++ 测试已重跑，1788/1788 passed，12.211 秒，exit 0。
- 真实游戏验收已过 7 项：camp_hub、battle_turns、battle_move、battle_combat、battle_skill_kill、battle_ai、camp_battle_loop（90.86 秒）。日志 /tmp/ya-new-main-rpg1-<name>.log；摘要 /tmp/ya-new-main-rpg1-validation.log 和 /tmp/ya-new-main-rpg1-remaining-validation.log。
- world_text 最初因缺少 PIL 退出 1；现已通过 uv --with pillow 提供依赖，并修正旧探针“无文字仍返回成功”的缺陷。新探针先拍零输入稳定对照，再逐个删除两个标签，分别改变 4628/2286 像素，应用正常退出。known-good/known-bad/尺寸与色彩模式不支持自检全部通过。最终日志 /tmp/ya-new-main-rpg1-world_text-final.log，自检 /tmp/ya-new-main-world-text-checker.log，现为八项真实能力全部通过。
- 途中一次 xmake show -t ya-runtime 瞬态 exit 255，立即独立命令成功；没有以重试成功掩盖日志，原失败在先前 camp_battle_loop 日志（当前成功重跑已覆盖该同名日志）。
- 首批仍需 review/fold 对应 RPG 计划与用户反馈 Notes。可用 git show 82fc608b68a4:.agents/plan/rpg-prototype/<文件> 读取历史。不要把旧计划声称存在但实际没有的 WorldTextDrawsGlyphsAtWorldPos/Text2DComponentRoundTrips 当作测试证据。历史 v1-landed 备份不必再复制一套，但有用契约/脚本必须评审保留。
- 测试遗留未跟踪 ya-ui-document-store-test-nosuch/（包含三个 JSON）不属成果，勿纳入提交。删除前核实绝对路径；不能 git clean。

## 第二批最终现场（本文件与代码一起 checkpoint）

- 父tip=7dc539751b486c342272a59ee4dc7d185767ee7e；本批 source mapping 见 progress.md/feature_matrix.json 与耐久 rpg2-applied.json，九笔源提交均已应用，**不可重复应用**。提交后用 git rev-parse HEAD 核对当前tip。
- final2 的 ya-runtime、ya-testing、2DRpgPrototype 三构建均 exit0；完整 C++ 1797/1797 passed、223 suites、12214ms、4 disabled。五个 Physics2D、四个 ParticleEmitter 新用例全部通过；补全了 adoptActiveScene 私有声明。
- 九项真实能力 post_look/fade_overlay/audio/particles/physics2d/party_growth/progression/world_text/camp_battle_loop 全部 exit0。成长实打 Victory!，Archer/Knight level2；粒子有4712/4523/6017px delta且无Emitter时稳定；fade黑0/清131且零输入稳定；音频2clip/5voice实际排队并resume。听感、bus/crossfade不在接受范围。
- 独立真实程序显式加载VK校验层，561frames/5.0s、exit0；VUID descriptorType-00331、pSignalSemaphores-00067为继承问题，仍未清除，不能称validation clean。GL后端尚未恢复。
- checker修复：PartySelfTest没有detail的末尾OK必须识别；known-good/known-bad/missing自检过。progression删除重复旧Menu1..3查询，复用camp_battle_loop的Action1..3助手；要求胜利+升级。fade移除独立SparkEmitter才做稳定对照，不放宽阈值。
- 所有运行job已collect、control status无live实例；history-auditor下一批只读审计已交付，无成员持有写scope。未跟踪ya-ui-document-store-test-nosuch/属测试残留，不提交、不clean。
- 耐久证据目录 /Users/mark/.local/share/ya-agent-evidence/material-rebuild-20261109/；最终构建、C++与每probe日志、截图、source map和SHA256清单一并归档。中间失败/修复记录与最终结果分开，不拿早期构建冒充最终二进制。

## 接班后的明确下一步

1. **用户最新优先级（高于此前RPG验收清单）**：RPG现有实现未来整体重构，后续仅必要构建/启动，不再补齐玩法探针、打磨HUD或现有内容；把时间转回引擎公共能力与资产/材质主线。不要重复运行本批已绿检查。
2. next-capability-batch.md 是只读审核，不是已执行记录；rpg3-prepared.json与九个patch均prepared-not-applied。按最新优先级缩减RPG内容验收，不把玩法未验证当作资产/材质主线的阻塞。
3. 公共locale/GUI/input依赖及Menu状态生命周期真bug仍需按能力恢复，但不要为现有RPG另造功能或测试。原manifest是初筛，不是执行账本。
4. 继续plan.md的P1–P7：typed资产、family边界、effective/resolve/encode、第四family OCP、per-flight GPU保活、VK/GL/device/editor/application验收。全量完成前不能替换main。提交message仅最终实现/验证，不含原分支、源hash或整理过程。

## 内存事件与未结束进程（用户明确追问）

2026-11-09 15:16–15:20 实测：16 GB 机器，swap used 约 32031.88 MB。当前没有 ya-runtime/ya-testing/clang/xmake/slang 活进程；本线所有后台 build/probe job 都已 collect，无 terminal session。

发现 /private/tmp/replay.py 历史恢复脚本（目标 /tmp/replay/test/client.smoke.mjs，数据来自 dsh-misc 的三条会话）在重放 bash 日志时再次执行 python3 replay.py，形成脱离父任务的递归链。633 个 Python 工作者的 top MEM 总和为 28.88 GiB（单个 45–77 MiB）；实际数量继续增至 636。这不是材质/RPG 代码或分类器脚本。

为阻止继续增长，Lead 当时对 root PID 17685 的递归族中 636 个确认为 Python replay.py 的进程发送 SIGSTOP，未更改其脚本/产物，也未终止其它会话；当时进程仍占内存。宿主重启后 root 17685 已不存在，但仍有612个暂停工人；Lead 按原PID清单并逐次复核命令和T状态，对这612个发SIGTERM/SIGCONT清理。随后 replay.py 工作者=0，swap used降到608.19MB，空闲比例59%。证据耐久目录 replay-cleanup.json。不能向旧PID盲目发信号。暂停 PID 记录 /tmp/ya-memory-replay-suspended.json 已备份，清理结果见上。不要重新执行未修正的 replay.py，它会递归；不要笼统 pkill python/killall。

DSH 主后端 PID 15162 的 vmmap physical footprint 3.6 GiB、peak 5.4 GiB；renderer PID 15161 为 964.8 MiB、peak 1.6 GiB。RSS 会漏算大量 swapped 页，不能仅凭 RSS 否认用户看到的 30 GB。

## 模型与会话

- Lead 会话：材质与资产系统重构及提交历史清理，session-baef78f5-3809-4ff5-9bd7-3b668a107352。
- 当前 durable 目标 goal-8a6130ee-b10a-45b3-b2f7-756649847d23，revision 2，active/armed（真人“继续”后已 resume）。同会话换模型应继续该目标；若恢复后 disarmed，真人要求继续时 resume，不另造目标。
- 先前子模型 allowlist 为 magpie/group/ds-v4-flash@high；宿主恢复后 list_agents 显示 Lead 与同一 history-auditor 已路由 yfy/gpt-6.1-sol，需以实时路由为准。Lead 无工具自行更换自己的路由。持久交接文件解决代码任务接班，不承诺额度耗尽时宿主自动切换模型。
- 日志与工作补丁的耐久备份位于 /Users/mark/.local/share/ya-agent-evidence/material-rebuild-20261109/；归档清单含内容 SHA256，临时目录丢失时先检查该目录。
- 内存/进度都必须主动简报。用户明确要求不要闷头干；不要等再遇额度中断才补交接。

# 材质与资产重构进度

## 当前状态

- 阶段：P0 已开工；历史恢复与基线验证在独立 `new-main` 线上进行，P1–P7 尚未开始。
- 代码：已从共同祖先建立 `new-main`，恢复首个构建入口提交；没有修改共享 checkout 的引擎源码、shader 或资产格式。
- 当前 main：`6b1a5d987c3eb321fac75e99aa43c649f194c6ca`，共享工作区已有其它未提交改动，继续保持不动。
- new-main：基于 `039570590228cb9f3df35fc00e6334e67c5d77e7`；worktree 为 `/private/tmp/ya-material-baseline-039`。当前 tip 以该 worktree 的 git rev-parse HEAD 为准，避免在被合并整理的 checkpoint 内自引用过期 hash。
- 旧 tip 回退引用：`refs/backup/material-rebuild-pre-rewind-20261109`；最终完成前不替换 `main`。
- 计划关系：本线采用旧 tip 的 `.agents/plan/asset-pipeline/` 中资产引用、文档、导入、依赖和打包设计输入；这些工件尚未恢复到 new-main，不可当作已存在的本线实现。P1 前必须与对应实现一并恢复必要契约，不另造竞争的资产系统。

## 设计结论

1. 旧 tip 审计：`Meta::AssetReference` 是裸字符串路径的字段元数据，不是独立资产引用类型；typed AssetRef 可由扫描器识别。039/new-main 尚无该扫描器，不能把旧 tip 能力当作本线已有实现。
2. 新持久资产关系应使用 `AssetAddress` 与 `AssetRef<T>`；裸字符串标记只用于有意保留的普通字符串字段，不设旧资产迁移读法。
3. 材质重构范围覆盖资产引用、MaterialAsset、统一实例、解析发布、technique/GPU、编辑器和历史收口。
4. 实现中的设计修正通过 decision log、feature matrix 和 progress 记录，不用双架构兼容分支掩盖冲突。

## 历史重建审计证据

- `git merge-base main origin/main` = `039570590228cb9f3df35fc00e6334e67c5d77e7`。
- `git rev-list --count 039570590..main` = `843`。
- 当前 tip 已保存为 `refs/backup/material-rebuild-pre-rewind-20261109`，值为 `6b1a5d987c3eb321fac75e99aa43c649f194c6ca`；候选基线另存为 `refs/backup/material-rebuild-baseline-20261109`，值为 `039570590228cb9f3df35fc00e6334e67c5d77e7`。
- `/private/tmp/ya-material-baseline-039` 已挂到 `new-main`，六个子模块已按 gitlink 修复；`git submodule status` 无漂移标记。
- `main` 当前仍为 `6b1a5d987`；`new-main` 的 bootstrap 来源是旧历史 `498dbfa392559780df92ff6b83b875e3b8a6f718`，不是在新线上沿用该提交 hash；没有共享 WIP 被纳入。
- `new-main` 的首个恢复提交解决了旧入口替换冲突：删除 `Script/ya.py`、`Script/ci.sh`、`makefile`，保留新 `ya`/`Script/ya_cli`；这是历史整理决策，不是材质实现。

P0 尚未实现材质/资产新架构；当前建立的是可复现配置与运行基线，整体验收仍未通过。

- 配置真 bug：旧脚本把六个子模块中的重型路径改成目录链接，设置 skip-worktree 隐藏差异；cache migration 又会吞掉合法 Git linked worktree，第三方只读步骤会破坏 Git checkout。现已由 index gitlink 决定独立检出，拒绝脏树/非空非 Git 目录，不强制恢复文件；缓存不再吸收 Git worktree，权限步骤跳过 Git checkout。
- 验证：连续两次 `./ya cfg` exit 0，六个 gitlink 均与 index 一致，Vulkan SDK 1.4.363.0。Git 集成用例 5/5 通过（幂等/切 gitlink/保护脏树/拒绝目录链接/保护非 Git 目录与缺失文件），恢复的 build/machine 锁自测全部通过。两个 JSON 计划工件均已完整解析。
- 构建：通过 machine-slot wrapper 构建 ya-runtime（341.813 秒）、ya-testing 与 HelloMaterial，均 exit 0。首次应用启动缺少 HelloMaterial 模块，是验证命令未建完整项目闭包，补建后再启动。
- 应用：HelloMaterial 在显式 VK_LAYER_PATH 下记录 Final Layer[0]: VK_LAYER_KHRONOS_validation、graceful shutdown after frame 30，exit 0。但校验不干净：已有 storage-buffer pool/usage 与 submit semaphore VUID；这是基线缺陷，必须在后续对应 RHI/材质 checkpoint 解决，不算 validation passed。证据日志 /tmp/ya-new-main-vulkan-p0.log。
- 单测：第一次 1788 个用例中 1757 passed、30 skipped、1 failed；唯一失败是 GUIWindowManagerTest.DragOverlaySessionIsExemptFromFocusAndInput 的 SDL Vulkan surface 初始化。在启动参数中显式指定 MoltenVK ICD 后，完整 1788/1788 passed，无 skipped，exit 0（13.590 秒）；另有原有 4 个 disabled 用例未运行。
- 文档门禁：恢复原 linter 后报告 18 条旧索引/链接违规、2 条预算警告；这些目录相对 bootstrap HEAD 无改动，未计为通过，随相应文档能力恢复收口。
- Shader：Limits.slang 的 MAX_POINT_LIGHTS_DEFERRED 两行由现有 Engine.jsonc → shader_config 生成链补齐；属于配置的生成投影，不手工剥离，也没有新增材质设计。
- 历史审核：首八笔游戏功能的依赖链已逐笔审阅；材质 header、shader、Design Python 和上游资产契约存在旧分类误判。只读分类器已独立复跑 128/128 双向自检；843 笔均保存完整路径、理由和 849 条实际 Git argv。当前分类为 631 replay-candidate、109 manual-review、102 fold-docs、1 bootstrap-source，drop=0；79 组建议批次明确不是执行队列。HelloMaterial 场景作者字段保守进入 manual。

本 bootstrap checkpoint 保留构建入口、锁、Git 检出所有权修复与可复现审核工具；未完成 P1–P7、GPU 基线缺陷和 docs gate。首批游戏能力在后续独立 checkpoint 验收，不以准备工作冒充功能推进。

## 首批能力 checkpoint：营地、回合战斗与世界文字

- 来源：189adae8fdbc、05c045c8b0cb、284cdba00531、3e5a9e3ae9fb、4a1623ba27f4、5ee39c0a5ffc、460199cf8775、82fc608b68a4，按顺序抽取有效代码；从 c29de428f546 仅恢复两条 raw-RPC CLI patch（control 与 bridge），不包含 wheel/ui.find 引擎改动。八笔功能合为一个 checkpoint。
- 真 bug：旧探针调用已删除 Script/ya.py；统一复用 rpg_control 的 ./ya 入口并去掉八份 socket/start 重复。世界文字旧探针未检测到像素仍报成功，现先做零输入稳定对照，再逐个删除标签验证出图变化；Pillow 通过 uv --with 显式提供。
- 构建：ya-runtime、ya-testing、2DRpgPrototype 串行 build wrapper 全部 exit 0；完整 C++ 测试 1788/1788 passed、12.211 秒、原有 4 disabled。
- 真实应用：营地/回合/移动/攻击/技能/敌方AI/返回循环/世界文字共八项通过。WorldText 零输入画面一致，删除 Hello/World 分别改变 4628/2286 像素，346 帧后正常退出；检查器 known-good、known-bad 与 unsupported 输入全部通过。
- 历史文档保留 v2 战术计划、契约和测量；五个 v1-landed 快照不重复复制，todo/checklist 内容折进现行计划，仅保留入口指针。旧文档虚构的两个世界文字测试名已从当前 evidence 移除；详细来源和验收见 rpg-prototype/progress.md。
- 仍未完成：文档门禁继承 18 违规/2 预算告警；Vulkan 基线 VUID 未关闭；此历史点尚无可运行的统一GL后端；P1–P7 尚未开始。八项能力通过不等于整线或跨平台通过。
- 跨模型交接入口 handoff.md 与审核工具已入 bootstrap；另一模型仅凭文档/状态成功接班核验。证据及 binary patch 在 /Users/mark/.local/share/ya-agent-evidence/material-rebuild-20261109/，内容 SHA256 清单已保存。
- 用户追问内存：定位 /private/tmp/replay.py 重放自身启动命令造成633个工人合计28.88GiB，先暂停，再按保存PID逐个核验并终止余下612个；工人清零，swap used从约32GB降到608MB。未改其脚本/产物。该链来自另一条dsh-misc历史恢复任务，不是引擎构建。

## 第二批能力 checkpoint（核心验收完成，保留明确限制）

- 源码按顺序取回后处理look、fade、SDL3音频、CPU粒子、Box2D、party成长、共享TextLayout七笔（26233d40efd7/2cf9f842ff8f/6d9a37d90886/1a2ca8bcb883/2f3ee6f78181/f5e9caeb361f/a81156e17c92），追加94d98b0333d2文字修复与7fc7cd959bd6物理精选闭包，同批九笔边界。
- 源码审核发现真bug：sensor不发事件、entity0被当作缺失、文字逐glyph吸附。修复在本批完成再验收，不留中间失败提交。
- 验收纪律：修探针旧CLI路径、成长失败也报OK、物理同值自比、fade按sleep误采phase、音频仅decode假绿、粒子拿动态颜色集作baseline。
- 资源预算防护：粒子每Emitter4096上限，finite dt/rate与无溢出计数；四个真实生命周期/边界测试加入测试目标。
- 最终三target构建exit0；C++1797/1797、223suites、12214ms、4disabled。九项真实probe均exit0，实际Victory与两位成员level2。独立应用561frames/5.0s正常exit0且VK校验层确实加载；继承VUID仍在。详细证据与限制见handoff.md和RPG矩阵。
- 用户最新优先级：RPG实现未来整体重构，后续只做必要构建/启动，不继续补齐玩法探针/打磨内容；优先恢复引擎公共能力并回资产/材质P1–P7。下一批只读审计已保存next-capability-batch.md，patch未应用。
- 用户2026-11-09规则：提交信息只描述最终实现和验证，不含旧分支或源hash；已用相同tree重写两笔message，bootstrap=0b5650ba6、首批RPG=7dc539751，待提交改动不受影响。详细来源仅留计划与耐久证据。

## 候选基线可行性审计

- `039570590..5c007fa66`：617 笔提交、1651 个文件变化，其中 740 个引擎源码文件、163 个测试文件、35 个 shader 文件和 10 个构建/Agent 工具文件发生变化。039 没有 `./ya` 或 `Script/agent/ya_build.py`，其 detached worktree 的 GUI 子模块也尚未检出，因此目前没有该点的构建通过证据。
- `5c007fa66..6b1a5d987`：226 笔提交、768 个文件变化，其中 295 个引擎源码文件、160 个测试文件和 25 个 shader 文件发生变化。5c 的独立 worktree `/Users/mark/1/craft/ya-baseline` 运行 `./ya cfg` 成功，记录到 Vulkan SDK `1.4.363.0`，shader 生成耗时 `38338.0 ms`；生成的 `.xmake`、`Engine/Intermediate`、`Engine/Saved`、shader Generated 和 build 均为忽略产物。
- 三个范围的 `git shortlog` 都只有 `godot42x <disyourself@qq.com>`，所以“干净”不能由作者字段单独证明：039 是历史共同祖先，5c 是已有计划记录的可运行验证基线。
- `AssetDependencyScanner.cpp` 在 039 和 5c 都不存在，只在当前 tip 出现；无论选择哪一个基线，资产依赖扫描和材质资产引用都必须作为新线能力重建，不能假定它随基线存在。
- 用户已确认采用 039 作为历史起点，并授权筛选式恢复：非资产/材质能力按 5–10 笔批次验证；资产/材质提交就地重构；允许合并、重排、删除垃圾提交。
- 旧初筛（643 replayable / 102 docs-only / 92 mixed / 6 asset-only）已作废，不能拿其中 102 个 docs-only 作 drop queue；现以只读分类器生成的完整 manifest 与人工 checkpoint review 为准。
- 清单：`history-replay-manifest.json`；规则：`history-replay-policy.md`。分类是保守初筛，任何混合提交在进入 new-main 前仍需逐批 review。

## 当前插入 checkpoint：工具链整合

按用户新增优先级先整合工具与脚本公共实现及 main 工作区的 AGENTS.md 修改，边界、适配和证据见 [tooling-integration.md](tooling-integration.md)。本 checkpoint 不计作 P1a 完成；资产迁移继续保留为独立未提交验收。main 指针保持原位。

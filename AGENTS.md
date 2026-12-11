# YA Engine

本文件提供跨任务约束和最小项目上下文。按需读取相关文档，不预读全部 skills、memories 或计划。

## 项目与入口

YA 是 C++20 游戏引擎，使用 XMake、EnTT、Lua/sol2 与自定义反射。当前默认构建后端为 Vulkan，同时有独立的 GL-only 构建目标（`--ya_vulkan=no --ya_opengl=on`）；`RHI/Backend/OpenGL/` 是活跃的 compatible 后端，不是历史残留，但能力仍以当前构建目标与设备事实为准，不代表 GL/GLES/WebGL 已全面可用。

```bash
./ya setup
./ya doctor
./ya cfg
./ya b ya-testing
./ya test --target ya --filter Suite.Test
./ya run HelloMaterial
./ya run-editor HelloMaterial
./ya control status
```

- 日常构建、测试与运行优先走 `./ya`。它与 `Script/agent/ya_build.py` 共用构建服务，管理 checkout 状态、机器槽位与并行度；不要用并行裸 `xmake b` 绕过它。
- Python 脚本使用 uv 和仓库指定的 Python 环境；不要依赖系统解释器。安装用 `./ya setup`，环境检查用 `./ya doctor`，配置用 `./ya cfg`。
- 引擎截图、输入与实例管理走 `./ya control`。原生方法使用 `control call --method`，例如 `capture_screenshot`；脚本命令不带该开关。只清理本任务拥有的实例。
- 多 agent 写代码或构建时优先使用各自的持久 worktree。先查看、复用槽位，结束释放归属；机器预算、checkout lease、桌面锁与回收详见构建 skill。共享 checkout 的提交必须有单一 owner。
- 构建权由 checkout owner 记录强制，但只在**车道（linked worktree）**里生效：main 是串行且已被 kernel flock 排他，不检查 owner 记录；交互终端里的人是根 owner。外人会在等锁前被拒；`./ya b --claim-owner` 显式接管（见构建 skill 的「checkout 构建权」）。

## 查找与路由

- 先查 [代码索引](.agents/code-index/README.md)，再搜索相关源码、公开类型与调用方；索引未收录不代表能力不存在。新增、迁移、重命名或删除能力时同步所属模块页。
- 不确定用哪个 skill 时，读 [skills 索引](.agents/skills/AGENTS.md)：按“我正在做什么、看到了什么”选，不按模块名。一个任务默认只进一个主 skill，所以**跨 skill 的结论必须在本文件给全**，不要指望在 skill 里翻到。
- 设计规则见 [架构契约](.agents/architect/README.md)。区分已批准规则、目标状态与源码偏差；不把现状自动追认为设计。已批准条款的规则正文和状态变更遵守该目录的批准约定。
- 计划工作先读 [plan/AGENTS.md](.agents/plan/AGENTS.md)。历史故障按需查 memories，历史记录不自动代表当前能力。
- 结果不对但没有报错时（截图全同、开关打开了画面没变、构建成功却还是旧画面、门禁拦提交），先查 [症状 → 规则](.agents/AGENTS.md) 那张表，再开始排查。

## 会静默错的三件事

这三条不用点开任何文档就该知道。写在这里的理由只有一个：错了不报错，只是结果错。

- **编辑器可执行文件是 `ya-runtime`，`ya-game-editor` 是库。** 改了 `Engine/Source/Framework/Render/**` 之后只建库不建 exe，`control start` 会以 `<target> is out of date with this build` 拒绝，绕过它则截到的是旧二进制的画面。最小构建集与 `--build` 见 [ya-build](.agents/skills/ya-build/SKILL.md) 核心规则第 7 条。
- **两张图完全相同时，先怀疑二进制或开关没进渲染侧，不要读成“没有回归”。** 同状态连拍两次本来就该相同；两个**不同**状态也相同，才是问题。
- **提交门禁对 `Engine/Shader/**`、RHI、`Render/Render2D` 的改动要求正文里有一行可复跑的验证**：`Verified: vulkan=<命令> exit=0`（或 `Verified: exempt <理由>`）。格式与豁免见 [project-init](.agents/skills/ya-build/references/project-init.md)。

## 文档维护

- 架构条款写 architect，稳定操作流程写 skills，历史事故写 memories，阶段目标与状态写 plan，一次性审查写 [review](.agents/review/)。
- 根入口只保留跨任务约束；完整路由只维护在 skills 索引。专题细节通过 references 按需展开。
- skill 与 reference 需要及时维护(总结、分类或者拆分)来避免无限膨胀。链接应相对文档可解析；稳定指导引用源码路径和符号，不维护签名清单或易漂移的行号。
- 文档检查是结构检查，不能证明语义或能力正确。改后运行 `./ya lint --only docs-index`；涉及工具逻辑时再跑相应回归。

## 工程判断

- 已有扩展点合适就复用；新增抽象依据职责、变化边界和维护收益判断。不以复用次数、函数行数、净删行数或提交数量代替判断。
- 区分权威状态与派生数据。缓存、快照和序列化表示可以存在，必须明确来源、更新、失效与持有关系，避免需要手动同步的平行权威。

## 项目约定

- XMake 是唯一构建系统；新增 agent 工具优先 Python (跨平台)
- 生成文件通过生成链修改。Shader-facing C++ 布局以 Slang 生成头为准，不手写 UBO、SSBO、push constant 或 indirect command 镜像结构。
- 一个公开头只有一个物理公开路径：模块 `0_include/<Module>/...`；include 使用公开路径。
- 坐标系: 3D 使用右手系（X-right、Y-up、Z-backward）；2D 使用左上原点（X-right、Y-down）。
- 日志使用 `YA_CORE_TRACE/DEBUG/INFO/WARN/ERROR/ASSERT`。命名、成员先于方法、`using` 等风格见 C++ skill；排版以 `.clang-format` 为准。
- 当前没有对外 release，资产格式不维护旧读路径、迁移工具或 legacy 别名。改格式时同步内容和消费者；若任务需要改变这一前提，先明确范围。
- 编译会输出很多噪音，一个warning会重复无数次，造成build日志过长，浪费token。需要定时处理这些warning（是设计原因的可以直接干掉，否则向用户提案说明）。此外 build log 应该按需读取，而不是全文一起读

### 注释相关
克制注释的生成，海量的注释并不能提升可读性，并且会作为后续重构的阻碍（让人觉得应该向像注释里写的那样设计）。
好的代码应该能够：从namespace、类名、函数名、参数列表就能够以极高的可读性让人明白这是个什么东西，能够轻易理解而不用跳到定义的地方去读注释,
而不是用 莫名其妙的命名 + 奇怪的文件命名来实现，然后再补上一堆注释。

## Rules
- 自我迭代: 项目的 agent files 需要不断维护与自我迭代。能够复用的工具、方法、流程、文档、约定等都应该被提炼出来，形成可复用的技能和约定。避免重复造轮子。
- 每个 bug 或用户负反馈都要沉淀成一个 check 或 lint（能自动判红就不靠记忆）：修完顺手加门禁行，新增检查必须带变异自检；确实无法自动化的，写进对应 skill/memory 并写明为什么。
- 禁止在tick中打印日志，这样会让log无法查看。仅允许临时debug用日志，用完需立即移除
- 所有修复都应该有完整可复现的方法。验证一个bug修复或者探索修复方式应该： 先实现能够观测到这个问题的场景/工具链接 -> 能够复现的场景。既然问题能 100% 能被复现和感知，那就是 100% 可处理的。
- 描述并引用某一个 commit, hash, tag, plan 方案 或者 todo 项等，不要只说代号，用户会忘记上下文，需要补充简介.
- 用户反复纠正、提及的东西，正确的应该记录下来让本项目的agent files 保持自主进化。这样可以减少用户的反复反馈以及防止agent 上下文切换产生的遗忘。
- 用户反馈的负面代码风格， 负面项目行为，负面架构设计，需要及时在项目中加lint。用lint来防止注意力涣散的Agent或人的行为。

## Git

- 提交只在任务要求或既有授权范围内进行。标题为 `[module] 做了什么`，不超过 72 个字符；正文以markdown形式结构化说明问题、选择与必要验证，不复述 diff。
- **push 前逐次征求用户同意**。本地提交、测试、门禁通过或上一轮推过都不构成推送授权；用户明确说“推”之前只做本地提交。这条目前没有自动门禁，是行为约定。
- 一个提交围绕一个可验收目标。实现相关的计划状态通常随实现更新；独立的文档、设计、工具或格式修正可以单独提交，不按扩展名推断虚假进度。
- 同一轮里对同一份 plan/文档的二次修正并入前一次提交（amend 或 rebase），不要追加第二个纯文档提交：门禁的 docs-repeat 规则会拒绝「连续两个只改 `.md` 且文件重叠」的提交；确实无关时用 `Git: allow-docs-repeat <reason>`。
- 代码、文档与提交消息里不写主机绝对路径（`/Users/<name>`、`C:/Users/<name>`）：命令用 `${workspace_root}`（仓库根）或 `${home}`，并写明平台（darwin/arm64、linux/x86_64）；录制的历史日志/基线按 `absolute_paths_allow.tsv` 例外，新增行与提交消息由 `absolute-paths` 门禁拦截。
- GPU 相关改动的 `Verified:` 格式和豁免见构建 skill 的提交门禁说明；它是可复跑的验证声明，门禁不会执行或证明声明里的命令。
- 车道分支先 rebase 到 main 之上，再用 `git merge --ff-only <branch>` 落地：main 是分支的祖先时这是快进，不产生双亲提交，图上仍是一条直线。**禁止的是合并提交，不是 merge**——`git merge` 不带 `--ff-only`（或 `--no-ff`）才会把两条时间线交错成一个双亲提交，那才是 review 时要自己对齐时间线的原因。
- 落地前先留 `refs/backup/<主题>`，落地后用 `git diff <改写前 tip> <rebase 后 tip>` 证明树内容零差异；判据是 `git rev-list --parents -n1 <tip> | wc -w` 等于 2（只有一个父提交）且 `git rev-list <branch> --not main` 为 0。
- 改写历史后必须把**标签与备份引用**一起指到重写后的提交：旧链只要有任何一个 ref 可达，它就会继续出现在图上，看起来仍是分叉。标签用 `git tag -f -a <name> <新提交> -F <旧正文>` 重指；只在会话内临时用的 `refs/backup/*` 把旧 hash 写进记录库后删掉，别让它长期当第二张图。判据是 `git rev-list <所有 recovery 标签与车道分支> --not main | wc -l` 等于 0。
- 改写历史仅限已确认属于自己、未发布且无人依赖的历史，并保护工作区和索引。共享、已发布或归属不明的提交保留历史，用后续修正或按目标 revert；不要把“历史干净”当作改写他人提交的授权。
- 独立 worktree 使用显式路径暂存并检查 staged diff。共享 checkout 先明确提交 owner 和已有 staging 归属；归属不清时在独立 worktree 形成提交。不得无条件运行 `git read-tree HEAD` 清掉原索引选择。
- 不用全仓 restore、reset-hard、clean 或 stash 处理混有他人工作的 checkout。重写历史与共享提交的具体步骤见相应 skill。

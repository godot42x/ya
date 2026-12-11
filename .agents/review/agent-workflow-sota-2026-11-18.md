# Agent 工作流 2026 调研：从“人审每个 commit”到分层验证

日期：2026-11-18。范围：GitHub / 工程博客 / 论文摘要。目的：针对 YA 变大后“lead team 推进快但质量低、用户逐 commit 把关又太慢”的取舍，列出可落地的先进做法。

## 结论

当前瓶颈不是缺少 lint：仓库已有 36 个 build-free checks、commit gate、OCR 覆盖清单和较完整的 plan/code-index。缺的是把信任分层：

1. 用户仍然每个 commit 都要看；但 review 的对象从“逐行读实现”变成“核对预期契约、偏差和证据”，前提是把预期先写清楚。
2. 不是相信 subagent 的“已完成”，而是独立 verifier 重跑证据。
3. 不是只增加 review 轮次，而是提高测试的“抗作弊能力”（mutation / property / differential）。
4. 不是继续堆 plan 文档，而是给每个任务可执行的验收条件，并用内部 eval 量化 agent 质量。

## 候选清单

| 方案 | 解决的问题 | 代表做法/工具 | 我们现状 | 优先级 |
| --- | --- | --- | --- | --- |
| 预期契约 / 变更面控制 | 让每个 commit 可核对“是否符合预期” | 任务 brief 写明允许路径、公共 API、行为、非目标、验收；偏离自动标记 | 无每任务允许面；用户逐行重建预期 | P0 |
| 风险路由 / review by exception | 只用于决定 reviewer 深度，不减少用户必审 | Meta RADAR；CODEOWNERS/rulesets；按路径、公共 API、schema、diff 大小分档 | 无风险分档 | P2 |
| 独立 verifier / adversarial review | lead team 自报“完成”不可信 | 独立 session/模型、只读、按验收标准重跑 | lead 自审；无独立 verifier 角色 | P0 |
| 变更大小纪律 / stacked changes | 大 diff 无法审、review 退化 | 小 PR、stacked diffs、merge queue | 近 100 个 commit 平均约 2,168 行变更 | P0 |
| 测试质量：mutation testing | 测试通过但没测到行为 | Mull/Dredd（C/C++）；只跑 changed lines | 无 mutation score | P0/P1 |
| 独立 oracle：property / differential / reference | 作者和测试共享盲点 | property-based、差分测试、参考实现、E2E | 以示例/截图测试为主，缺系统性的 oracle | P1 |
| 内部 agent eval | 不知道哪个模型/任务类型可靠 | 20–50 个历史任务、隐藏测试、cost per success | 无 golden set、无 per-route 成功率 | P0/P1 |
| 测试影响分析（TIA） | 全量测试慢，反馈周期长 | 模块→测试依赖图；先 shadow，后 affected-only | 无自动 affected-test 选择 | P1 |
| 计划/规格/测试前置 | 需求含糊，agent 自由发挥 | GitHub Spec Kit 的 Specify→Plan→Tasks→Implement→Converge；plan/test review | 有 plan，但验收多为文字 | P2 |
| AI review bot | 第一层过滤 | PR-Agent、CodeRabbit、Greptile、Copilot review | 已有 OCR delegate 覆盖清单；无 native reviewer | P2 |
| 静态分析与 sanitizers | 机器可查的缺陷 | clang-tidy、Infer、ASan/UBSan、libFuzzer | 36 checks 中没有看到 clang-tidy/ASan 门禁 | P2 |
| 架构 fitness functions | 防止跨层依赖与重复实现 | 依赖规则、include 边界、架构测试 | 有部分 lint/architect，但无系统依赖门禁 | P2 |
| Agent 可观测性 | 不知道时间/成本/返工花在哪 | 任务级 trace、成功率、返工率、tokens/成功任务 | 无统一台账 | P1/P2 |
| Provenance / evidence gates | 证明“谁改了什么、证据在哪” | gitsign、SLSA、commit trailer、证据包 | 有 Verified: 行；无统一证据包 | P2 |

## 重点调研

### 1. 预期契约：让每个 commit 都“可核对”

先澄清：用户仍然每个 commit 都看，目标不是筛掉 commit，而是确保改动符合预期。RADAR 的“低风险直接 land”解决的是 review 数量，不是 intent alignment，不能直接照搬。

更适合我们的做法是把“预期”从用户脑中搬到任务契约里：

- 任务开工前写 Change Contract：允许改哪些路径、是否允许公共 API/公共 header 变化、预期行为、非目标、验收命令、预期 diff 规模。
- 成员提交后产出 Change Manifest：实际改了哪些文件、哪些偏离了契约、证据包路径、未完成项。
- `./ya review contract` 对照实际 diff 和契约：出现未授权路径、未批准公共头变化、跨模块改动或缺失验收时，直接标红。
- 用户的 review 变成：看契约、看偏差、看证据；仍然是每个 commit 都看，但不用从 diff 反推“本来想做什么”。

风险分档只保留一个用途：决定 reviewer 深度（lead 看还是用户看、要不要加运行时验证），不是决定“这个 commit 不用看”。

行业数据只作背景：2026 年 PR 中位数约 72 行，实践上大 diff 的 review 质量会明显下降；Meta 的 diff 体积一年 +105.9%。所以比“风险路由”更基础的杠杆是**把 commit 变小**。

### 2. 独立 verifier / adversarial review

- GitLab 的验证 playbook 明确说：review agent 如果和作者共享同一套假设，会“因为输入相似而同意”，必须用独立 session/模型，甚至 adversarial review。
- Claude Code 团队的经验：先给 agent 可运行的东西（测试、build、截图），要求它展示输出；再用 fresh context 的 subagent review diff；独立 grader 在小任务上能显著提高成功率。核心不是“再问一遍”，而是让不同上下文的 agent 检查证据。
- 对 YA：给每个 worker 规定“证据包”格式：
  - 验收项 / 执行命令 / exit code / 关键输出 / 产物路径 / 未覆盖项。
  - verifier 只读、不能改代码，按同一验收项重跑；不通过则回给原 owner，不进入 lead review。
  - lead 只看 verifier 的 PASS/FAIL 和证据摘要；高风险项再由用户看。

### 3. 测试质量：mutation + 独立 oracle

- Claude Code 团队：如果只能选一种测试，先选 E2E；E2E 难被“测试通过”骗过；再补 property/differential 测试。agent 写的测试可能只是“让测试通过”，不是验证行为。
- Stackness：Google 在 760,000 个变更上跑了 17M 个 mutant；开发者认为 82%–89% 的 mutant 值得修；只对 changed lines 跑 mutant 是可行路径。C/C++ 可用 Mull（859 stars，Apache-2.0）或 Dredd（2026，针对大 C/C++ 源码级 mutation）。
- 对 YA：先在 Core/Json、Resource 资产编解码、反射序列化这些“纯逻辑 + 已有测试”的模块试点，只跑 diff 内 mutant；不在 RHI/GPU 生命周期上先跑（成本/语义复杂）。
- 独立 oracle：JSON/资产 round-trip property、旧实现 vs 新实现 differential、shader 生成头一致性；这些比增加 review 轮次更能防“测试写错”。

### 4. 内部 agent eval

- 2026 的一致建议：不要只看 SWE-bench；从自己仓库选 20–50 个真实任务，保留隐藏测试/验收，跑候选模型/agent，统计 pass rate、review findings、返工、cost per successful task。
- 任务来源：历史修复提交（有 before/after 测试）、近期回归、真实的 plan checkpoint。评分不只看“测试通过”，还要看 diff 质量和是否引入新问题。
- 对 YA：先建 10 个任务（Core/Resource/GUI 各几条），用 worktree 隔离；每个模型/路由跑 3 次；两周内就能看出 lead team 的问题出在模型、prompt 还是任务粒度。

### 5. 变更大小 / stacked changes / merge queue

- 行业数据：2026 年 PR 中位数约 72 行；超过 ~250 行 review 质量明显下降。Meta 的 diff 体积一年 +105.9%。
- Graphite 的 stacked diffs / merge queue、GitHub 的 stacked PR（2026）解决的是“大变更拆成可独立 review 的链”和“合并时自动重跑”。
- YA 没有 PR 流程，不必照搬 Graphite；可落地的是“变更列车”：
  - 每个 checkpoint 一个 commit，单 commit 目标 ≤300 行或一个可验收行为。
  - lead 按 stack 审，而不是按单个 commit 审；用户只看高风险 checkpoint。
  - 合并前按顺序重跑 gates，避免“前一个 commit 绿、合并后红”。

### 6. TIA、静态分析、规格前置

- TIA：先做模块→测试映射（xmake target + compile_commands），shadow 模式记录“如果只跑 affected 会漏哪些”，再切 affected-only；不能一上来省测试。
- 静态分析：clang-tidy + compile_commands 是最便宜的增量门禁；ASan/UBSan 用于运行时生命周期；libFuzzer 用于 JSON/资产解析。它们抓的是 review 容易漏的类别。
- Spec Kit：工具很大（150k stars），但我们的历史里已经出现过 speckit prompts 并被清理；不建议重新引入整套流程。可借用的是“先规格/测试，再实现”的纪律，而不是工具本身。

## 不建议现在做

- 把 CodeRabbit/Greptile/PR-Agent 当成批准者：AI review recall 仍只有约 26%，会制造虚假安全感；最多做第一层过滤。
- 重新引入完整 Spec Kit 流程：历史已清理，当前 plan/skill 已承担大部分职责，收益低于维护成本。
- 把 code-review-graph 作为默认基础设施：实测 C++ 调用边约 90% 未解析，头文件 include 不解析，适合 UI 子图试点，不适合全仓门禁。
- 用更多 review 轮次解决 agent 质量问题：GitLab 提到同一 MR 跑 10 次会出现 10 组不同 findings，固定轮次后必须停；多轮 review 不是验证。

## 当前决定：只做 Change Contract

用户判断：独立 verifier、内部 eval harness 和 mutation 试点都没有明显的质量提升保证，暂不推进。

已落地的最小改动：

1. `lead-engineering/references/brief-template.md` 的派发模板增加 Change Contract 字段：允许写、禁止写、公共接口、预期行为与非目标；明确它只是当前这笔提交的摘录，不另建计划。
2. `lead-engineering/SKILL.md` 的 Brief 要求改成“每笔提交的允许面”，Review 增加“实际 diff 是否越过允许面”。

不再新增单独的 plan 文件、风险分档或第二套权威；plan 任务卡仍是唯一来源。

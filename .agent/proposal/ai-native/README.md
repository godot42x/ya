# AI native 引擎：远期方向总览

Status: **提案**（2026-11-30 调研落盘；未批准、未排期；各篇只写缺口、判据与第一步，不写实现方案）

起因：用户问「作为没有历史包袱的自研引擎，AI 时代该怎么计划未来；MCP、CLI 是旧软件为兼容 agent 做的妥协，
怎样更 AI native」。

## 核心判断

MCP / CLI 本身不是妥协——它们是传输。妥协在于**传输背后的表示**是为 GUI 与人手设计的，agent 只能隔着
一层桥去操作它。AI native 的含义是：引擎的权威表示本身对 agent 可读、可改、可观测、可复现、可验证，
并且可以便宜地并行跑很多份。

业界 2026 年的事实支撑这个判断：

- Unity 在 2026 年弃用了编辑器内的 MCP server，改为 Unity CLI；官方文档说直接命令（`unity command` /
  `unity eval`）「更快、更省 token」，MCP 只留给不能跑 shell 的 harness。
  （[Unity 文档](https://docs.unity.com/en-us/unity-cli/replace-mcp-server-unity-cli)，2026-11-06）
- Unreal 5.8（2026-06）把实验性 MCP 嵌进编辑器进程；资产仍是二进制，agent 改不了磁盘上的东西。
- 一次 25 个 3D MCP/skill 的同题实测里，不装任何工具、让 Claude Code 直接写 Blender Python 也全部正确；
  工具只让 20 个里的 17 个更快，**没有让任何一个更正确**。
  （[awesome-3d-skills](https://github.com/zhuyansen/awesome-3d-skills)，2026-11-08）
- 为 agent 从零设计的无窗口引擎 vork：场景即 JSON、入门文档约 2,500 token、`vork help limits` 主动声明做不到
  什么。（[Voyager 评测](https://voyager.so/blog/best-3d-engines-for-ai-agents)，2026-11-06）

结论：瓶颈是**闭环质量**——写 → 跑 → 看 → 判 → 修——每一圈的成本与可信度，而不是协议。

## 判据（引自 Voyager 的六问，作为本目录所有提案的验收口径）

| 问题 | YA 今天 |
| --- | --- |
| 文本进：能否靠改文本改世界 | 场景、UI、材质是反射 JSON；registry 有 53 个命令 |
| 无窗口出像素 | `./ya shot`、`capture_screenshot`、`capture_render_target`、离屏任务 |
| 错误可读 | 渲染层「具名拒绝」、lint 的 `fix:` 行；运行时错误仍多为日志字符串 |
| 读得完 | `.agent` 体系很全，但没有面向**引擎使用者 agent** 的精简入口 |
| 坏不了 | `eval_js` 可执行任意脚本，无事务、无沙箱 |
| 功能够用 | 渲染强，物理/音频薄（各约 600 行） |

## 各方向

按依赖与杠杆排序，越靠前越是后面的地基。

| # | 方向 | 一句话 | 远近 |
| --- | --- | --- | --- |
| 1 | [反射即接口](reflection-as-interface.md) | 手写自动化方法收敛为反射派生的 query / patch / invoke + schema | 近 |
| 2 | [确定性与时间旅行](determinism-and-time-travel.md) | 固定步长 + 输入录制 + 帧分叉，bug 即可重放文件 | 中 |
| 3 | [语义观测](semantic-observation.md) | 像素之外给出「谁画的、为什么这样」的结构化帧 | 中 |
| 4 | [世界即事务日志](world-as-transaction-log.md) | 编辑是操作日志：undo、热重载、多 agent 并发、世界分支同源 | 中 |
| 5 | [验证一等公民](verification-first-class.md) | 结构化错误、能力边界自述、可执行的 `Verified:`、agent 玩家 | 贯穿 |
| 6 | [可微渲染](differentiable-rendering.md) | 用 Slang autodiff 把「调参数」变成反问题 | 远 |
| 7 | [意图层](intent-layer.md) | 场景存意图与约束，数值可由求解器重推 | 远 |
| 8 | [不追的方向](what-not-to-chase.md) | 世界模型、全神经渲染：只取局部替换 | — |

## 推荐顺序

1 → 2 → 3 是一条线：接口统一后，录制与观测都只对接一个面。4 依赖 1 的 patch 语义，与 `editor-undo-redo`
合并考虑。5 不单列阶段，每个方向的第一步都必须带它的判据。6、7 在 1–3 落地前只做 spike。

与当前路线的关系：1、2 可以直接成为 recovery「核心运行时」「工具链」两组的验收口径——找回旧 main 的
自动化方法时，先问它能否被反射接口取代，避免把手写方法原样找回。

## 不在本目录

- 引擎自身开发流程（`.agent` 文档派生化）属于 skills / 工具线，不写在这里；思路见
  [验证一等公民](verification-first-class.md) 末节。
- 运行时 LLM NPC、生成式内容：是产品方向，依赖 2、5 做兜底，等地基后再提。

## 来源可信度

调研于 2026-11-30，经免费搜索聚合与一手页面抓取；外部内容未经实测。各篇引用处注明日期；未能抓到一手页面的
标「转述」。

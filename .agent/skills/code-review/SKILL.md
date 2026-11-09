---
name: ya-code-review
description: YA Engine 分层与语义归属 review：导入类型不外泄、能力属于框架而非调用方、能推导就不存储。
---

# Code Review — 边界与语义归属

审查一个提交时，先问三个归属问题，再谈细节：**这个状态属于谁？这个语义属于谁？这个失败模式属于谁？**
本仓历史上反复出问题的地方几乎都能归到这三个问题上，而不是"代码写得不漂亮"。

## 何时用

- review 别人的提交 / 自己的提交合入前；
- 设计一个新能力，不确定该放组件、系统、自动化还是编辑器；
- 发现"能跑但别扭"的实现，需要判断是补丁还是改架构。

与其它 skill 的分工：`debug-review` 管崩溃、日志纪律与 diff 自检；`cpp-style` 管命名与类布局；本 skill 管**分层与语义归属**。

## 三个归属透镜

### L1 边界：跨层类型与词汇

**问句**：这个类型属于哪一层？它出现在这一层是"数据恰好在这里"还是"这一层真需要它"？

| 分层 | 允许出现的词汇 |
| --- | --- |
| 导入层 `Resource/Import/**` | `Imported*`（Assimp/glTF 语义） |
| 资源核心 `Resource/Core/**` | 引擎类型（`Skeleton`、`SkeletonAnimationClip`、`SkeletonPose`）+ 唯一的 imported→native 归一化 |
| 运行时 `ECS` / `Scene` / `Render` | **只允许引擎类型**；出现 `Imported*` 即为泄漏 |
| 应用层 `Applications/**` | 可以选择性地知道"自动化/编辑器"这类应用概念 |

原则：**归一化只发生在导入边界，且只有一份**。两条路径（内嵌 animation、外挂 clip）共用同一个转换函数，不是各写一份。

反例（2026-10-25 实测）：外挂 clip 路径把 `ImportedSkeletonAnimationClip` 一路带进 `SkeletonAnimatorComponent` 与 `AnimationSystem`；内嵌路径却早已归一化。同一个概念出现两种语言，等于边界只守了一半。

### L2 语义：能力属于框架，不属于调用方

**问句**：这个行为是引擎能力，还是某个调用方（自动化 / 编辑器 / demo）的策略？

- 能力 → 组件字段 + 系统分支（例如"固定在第 N 帧"是播放模式 `Loop/Once/FixedFrame`）；
- 策略 → 调用方写字段（自动化只设置 `_animatorMode = FixedFrame; _fixedFrame = N`）。

反例（2026-10-24）：`AnimationSystem` 里出现 `if (isPinned())`，组件上长出 `pinToTime/unpin/isPinned`，自动化每帧遍历 registry 调这些 API。三个层同时知道了"自动化要截图"这件事。

**验收这种拆分**：删掉全部自动化代码后，能力仍可用——例如手写场景把 animator 设成 `FixedFrame=12`，不带任何 CLI 参数，渲染结果必须与"CLI 定帧 12"逐位相同。

### L3 状态：能推导就不要存

**问句**：这个值能由已有身份/配置推导出来吗？存下来会不会出现两份真相？

正例（2026-10-25）：prefab 实例的子实体 UUID = `mix64(instanceUuid ^ mix64(sourceUuid))`。既满足"两个实例不同身份"，又满足"重载不变"，因此**场景文件只写实例根**，子实体不落盘。

反例：把推导结果存进文件，再靠"同步/修复"逻辑维持一致——两份真相，迟早漂移。

> 第四条透镜（2026-10-25 补）：**作者态 vs 派生态**。一个组件常同时含两者（`_clipPath/_animatorMode` 是作者写的，`skeleton/pose/_time` 是运行时派生的）。任何「重建这个组件」的路径都要回答：作者态活下来了吗？正确形状是 in-place 重置派生部分（`detachSkeleton()`），不是删组件再新建；并且要有一条「重新实例化后作者态仍在」的测试。

## L4 复杂度与可读性（review 必答）

功能正确不等于可以合。每个 diff 还要回答三个问题：

1. **这个改动让读懂这条路径需要多记几个概念？**（新增的层、注册表、模式位、回调、参数）
2. **同一份知识有没有被写成两份？**（默认值、字段名、路径规则、白名单各写一遍，就是两份真相）
3. **一年后的人能不能只靠名字知道它在做什么？**

### 判据

- **净复杂度守恒**：新增一个框架概念（stage / screen-space point / registry / 模式位 / 回调层）必须至少换来「≥2 个调用点复用」或「删掉 ≥1 个特例」。只为一个效果开的点，就是加层。
- **知识单一**：同一个决定在两处各写一遍就算错——默认值、可用名列表、路径解析规则、字段名映射，都只能有一处。
- **结构上限**：单函数超过一屏（约 80 行）、三层嵌套条件、或一个函数同时做「读文件 + 校验 + 写盘」，review 打回要求拆开。
- **命名**：禁止同名不同义；新增 `Manager / Helper / Utils / Data / Info` 这类模糊词需要具体理由；`bool` 参数在调用点必须读得懂（否则改枚举）。
- **重构要净删**：行为不变的整理，净删行数与「删掉的特例数」是加分项；「新增 200 行只为绕过一个已存在的问题」需要在提交体里解释为什么不修根。

### 提交粒度

一笔提交 = 一个可验收的目标，不是「一次保存」。以下都算碎片化，合并前用 `git rebase -i` 压进相邻提交：

- 只改 plan / progress / 文档，而同分支的代码改动在另一笔；
- 只改一个脚本的一行，其实是上一笔的补丁；
- 「修正上一笔的命名/缩进/注释」——它本来就不该单独存在；
- 同一目标的实现、测试、progress 被拆成三笔。

只有真的独立可验收才保留。历史是给以后排障用的，不是给「今天做了多少事」记账用的。

### 可读性红旗

| 红旗 | 通常意味着 |
| --- | --- |
| 同一个默认值/白名单在两个文件里各写一次 | 改一处另一处忘了，是下一个 bug |
| 新增第三层间接（registry 套 registry、回调里再注册回调） | 为了不改调用方而加层，调用方反而更难懂 |
| 一个函数同时「读—验—写」 | 三件事各有失败语义，混在一起无法单独测试 |
| 新参数只为一个调用点存在 | 该参数其实是那个调用点的策略，应留在调用方 |
| diff 里出现「为了兼容上一种写法」的第二个分支 | 两种写法并存是迁移没做完，不是兼容 |
| 提交只改了一个 plan / 单个脚本 / 格式调整，且与同分支的代码无耦合 | 提交碎片化：应该合进相邻提交，否则历史里全是噪声 |

## 快速红旗清单

扫 diff 时先看这些词，出现就停下来问归属：

| 红旗 | 通常意味着 |
| --- | --- |
| `Imported*` 出现在 `ECS/Scene/Render` | 归一化漏在导入边界 |
| 系统里出现 `automation` / `pin` / `screenshot` / `smoke` | 调用方策略泄漏进框架 |
| 组件里出现只有某个调用方会用的 flag | 能力没有被建模成模式 |
| 文件里存了可推导的 id / 位置 / 哈希 | 两份真相 |
| 新接口只在调用点"拼"出语义（`setX` + `setY` + 调用顺序约定） | 缺一个显式状态机 |
| `assert` 保护"必须存在"的约束 | release 下是 UB（见 `memories/` 与 `Entity.inl` 现行实现） |
| 捕获/日志语句在每帧路径里 | 刷屏与抖动（`debug-review`） |
| 提交混了两个可验收目标 | 回滚与 bisect 都变难（规则 12/13） |
| 文档/格式层出现用途词（把 `Prefab` 当文件 kind） | 格式与用途两个轴被压成一个词，迟早分叉 |
| 一个序列化组件被 `removeComponent` + 重新 `addComponent` | 作者态被静默重置；重建只能重建派生部分 |

## 落地检查（可门禁化）

```bash
uv run --python 3.12 python -m ya_tools.checks.ya_agent_layering_lint            # 报告，退出 0
uv run --python 3.12 python -m ya_tools.checks.ya_agent_layering_lint --strict   # 有违规退出 1
```

规则：

- A：`Engine/Source/Framework/{ECS,Scene,Render}` 不得出现 `Imported*` 资源导入类型；
- B：`Engine/Source/Framework/ECS/Systems` 与 `Render/Render3D` 不得引用 `AppAutomation` / 自动化配置键；
- C：禁止"自动化专用 API"命名回流（`pinToTime`、`isPinned` 之类）。

新增规则时**先报告再门禁化**：规则一旦进 `./ya ci --group gates`，它就必须对当前树是绿的或有明确 baseline。

## 提交与验收习惯（与规则 11–14 对齐）

- 一个可验收目标一笔 commit；计划文件同笔；
- **行为不变的重构要给"逐位相同"的证据**（md5 / 像素差 0），否则它就不是重构；
- 修既有违规时，先给"修复前违规清单"，再给"修复后 grep 为空"；
- 删除 API 比保留 deprecated 包装更干净——除非有跨线调用方，那要先迁移。

## 参考

- 具体事故与判定过程：`references/incidents.md`
- 场景生成物边界：`../scene-object-boundary/SKILL.md`
- 反射与组件 JSON：`../reflection/SKILL.md`
- 资源系统与 resolve：`../resource-system/SKILL.md`
## 红旗：子控件按具体类型向上查找

看到 `paintSelf` / `handleInputEvent` 里出现 `dynamic_cast<SomeParentType*>(getParent())` 或沿祖先链遍历找特定类型，
直接判为分层倒置：外观/状态的耦合必须走「父推值」或「框架提供的继承缝」，不能靠子控件猜父控件身份。
同类红旗：子控件 include 兄弟/父控件的头只为拿它的类型；`paint` 路径上有 RTTI 或祖先遍历。

测试契约变更的审查案例见 [stale test assertions](../../memories/stale_test_assertions_after_contract_change.md)。

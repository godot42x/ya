# Showcase Roadmap — 项目级总计划

2026-10-07 立项。这是**伞形计划**：只定目标、优先级、依赖和执行规则，不写实现细节。每条工作流开工时，要么挂到已有活跃线，要么新建子计划目录（五件套 + 自己的问答门禁），细节在子计划里定。

当前推进顺序（2026-11-29 重排）：见 [priority-2026-11-29](priority-2026-11-29.md)——历史主线的功能找回优先，前置三项（台账对账、Texture 创建收敛、P5 能力位与门控）；GL P4/Web 导出整体后置。

## 0. 目标

面向 2027 年春的系统岗面试（偏 UI，目标高薪），用一个引擎同时证明：gameplay、编辑器工具、引擎与渲染、C++ 基础、架构能力、解决问题的能力。

终态验收（全部 P0 完成即达成）：

1. **2D demo 可完整玩通**：RPG 系统齐（背包 / 任务 / 存档 / 商店 / 对话），数据驱动，打包后在干净机器上运行。
2. **3D demo 可完整玩通**：第三人称探索解谜，能撑起渲染展示（多光源阴影、CSM、IBL、后处理），打包后运行。
3. **性能有数字**：同一条基准命令在 macOS（开发机）与 Windows 独显机上产出前后对比表（帧时间均值 / p95、pass 级 GPU 时间、GPU 显存、进程内存——后两者分开统计）。
3b. **自研 GUI 框架以独立应用展示**：gui profile 构建的 GUIWorkbench 打包可运行，交互场景与像素门禁全绿。
4. **已知半成品收口**：§3 R 组 P0 项全部完成，文档不再声称不存在的能力。
5. **可讲清楚**：每条完成的工作流留一份吸收笔记（§5.4），面试要讲的子系统有设计文档与架构图。

## 1. 已拍板的决策（2026-10-07 立项，2026-10-11 追加）

| 议题 | 决定 |
| --- | --- |
| 时间线 | 不设硬截止。全部排出来，按 P0 / P1 / P2 分档；靠 agent 并行推进，用户最后吸收（吸收按 §5.4 随工作流收口时产出，不压到最后）。 |
| 渲染缺口范围 | 全收：测量设施、frames-in-flight 1→2、RDG 编译缓存与 pass 剔除、transient 纹理别名、点光源阴影 GPU 剔除、CSM、后处理补齐、async compute、bindless；另加独立渲染线程、内存与显存统计和优化、压测。 |
| OpenGL | 推迟。源码保留，文档改正（现在不参与编译）。bindless / async compute 等新能力走 RHI 能力开关并保留降级路径，不堵死以后的 GL 或低端后端。 |
| 多线程渲染 | 指**独立渲染线程**：游戏线程与渲染线程流水线化，提交一帧快照交接。 |
| 性能测量平台 | 两边都量：macOS 日常开发，Windows 独显机出正式数字（Windows 由用户执行同一条命令回传结果）。 |
| 3D demo | 先做第三人称探索解谜（A）；进度允许再扩展到轻动作（B：战斗、敌人 AI、动画状态机、受击反馈）。素材用公开资产（按许可证）加自制。 |
| 2D demo | 先还现有待办和遗留债，再做背包 / 任务 / 存档 / 商店等系统，打包成可完整玩通的 demo。 |
| GUI 活跃线 | 纳入总计划，按优先级排（§3 U 组）。 |
| 纯 GUI app 线 | 2026-10-07 用户补充：`ya_profile=gui` + GUIWorkbench 是自研 GUI 框架的独立产品线，单列 GA 组。 |
| 内存口径 | 2026-10-07 用户强调：GPU 显存与进程内存是两个东西，分成 M4 / M8 两项分别统计、分别优化。 |
| 音频 | 先定引擎自己的音频接口，后端接 miniaudio 快速出效果（P1）；自研混音器与空间化在同一接口下替换（P2）。不走 OpenCL（混音是低延迟小数据 CPU 工作）。 |
| 3D demo 范围（2026-10-11 方向审查） | 3D 完整 P0 维持，不因返工或文档债缩水；G3.0 方案问答还没做，是当前最大的优先级风险。 |
| GA2 / GA3（2026-10-11 方向审查） | 第一版实现不提交：GA3 平行实现了一套基准、只有 debug 短跑没有 profile 数字；GA2 场景用像素坐标回放并放宽了断言。按 GA3r（共享基准会话）/ GA2r（场景按控件定位）返工后再提交，归 `gui-app/`。 |
| RPG 目录名（2026-10-11） | 规范名 `2DRpgPrototype`；大小写统一归 W5。 |
| 伞形计划边界（2026-10-11） | 本计划只定优先级、依赖与执行规则，不直接改代码；GA 线迁 `gui-app/` 子计划。 |
| 3D demo 立项（2026-10-12） | G3.0 方案问答两轮收口，子计划 `3d-demo/`（五件套齐全）。玩法 = 庭院 → 地下室探索解谜，验收 = 打包后走通到结局 + 性能叠加层 + 录屏。物理组件加 Kinematic / 传感器 / glTF 网格与 convex 碰撞 / 接触事件进 ECS；角色控制器走 `JPH::CharacterVirtual`（推箱在接触回调加冲量）；动画按名播放 + 双 clip 交叉淡入（素材缺 push 用 walk 顶替，已知缺口）；第三人称弹簧臂 + InputMap 鼠标轴；`world.spawn(path)` + 世界计时器；三区光照依赖 R15b + **聚光灯阴影（新增项）** + R2 + R3；G3.11 依赖 A1 与 F5 指标口径修正。素材推荐 KayKit 全套（全 CC0）；Quaternius 许可证已改版为 QAL v1.0（禁止再分发素材本身）降为备选。待用户确认：示例项目目录名、素材最终选型。 |

待定（2026-10-11，不是决策）：G2.5 在 todo 与矩阵里标了完成，但 demo 没有音频，而 §4 依赖图里 A1 原定排在 demo 打包之前。G2.5 的验收口径（打包冒烟是否要求音频在场）需要用户确认。

## 2. 原则

1. **不平行造计划**：已有活跃线覆盖的内容挂到那条线推进，本计划只登记优先级和依赖；新内容才新建子计划目录。
2. **先量后改**：M 组基准设施先落地，之后任何性能相关改动都必须给出同一条基准命令的前后数字，写进对应 progress。
3. **demo 驱动引擎**：demo 需求逼出的引擎改动优先；与 demo 和面试叙事都无关的打磨降档。
4. **能力开关 + 降级路径**：新 GPU 能力（bindless、async compute、descriptor indexing 等）经 RHI capability 查询启用，缺失时走现有路径，并有测试覆盖两条路径。
5. **诚实文档**：代码里没有的能力不写进 AGENTS / skill / README。

## 3. 工作流与优先级

优先级含义：**P0** = 两个 demo 可玩 + 有性能数字 + 半成品收口所必需；**P1** = 显著加强叙事或工程质量；**P2** = 持续演进。

### W — 收口与文档（P0，小项）

| id | 内容 | 优先级 |
| --- | --- | --- |
| W1 | 根 `AGENTS.md`「兼容 OpenGL」等过时声明改正；`render-arch` skill 里已不存在的符号（如 `RenderFrameCoordinator`）改正 | P0 |
| W2 | B2 遗留：`MethodCall::arguments` 吞普通表收窄为 owner 参数；`bindSelf` 旧注释；`ScriptProperty::serializedValue` 未用；属性预览只建不销；`Npc.lua` 的 `world.find("Player")`；`spawnSprite` 默认贴图写死；自动化按名字 `Player` 找实体；`GridMoverTest.lua` 未进 gtest | P0 |
| W3 | `GUIWindowManagerTest.IsolatesPointerFocusCaptureTooltipDpiAndSnapshot` 间歇失败定位 | P0 |
| W4 | ~~profile 构建下 5 个 GUI 测试栈损坏崩溃~~ **已结（`4e95276d`）**：不是 profile-only 栈溢出，是 `UIFrameBuilder` 的 `_ctx` 为 `const UIFrameBuildContext&`，`UIFrameBuilder(UIFrameBuildContext{})` 把引用绑到临时对象上，随后 `build()` 拷贝已释放的栈。5 例全部把 ctx 绑到临时；debug 全过是因为 profile 的计数分配器改变了分配行为而暴露出来。改为按值持有 | ~~P1~~ 完成 |
| W5 | **已结（`c377e0df`）**：RPG 示例目录统一为 `Example/2DRpgPrototype`——索引、目录项、`.yaproject` / `.yamodule` 与代码、测试、脚本里的路径用同一种大小写 | P0 |

### M — 测量、压测与内存（P0 起步）

| id | 内容 | 优先级 |
| --- | --- | --- |
| M1 | pass 级 GPU timestamp（RDG executor 逐 pass 打点，结果按 pass 名汇总） | P0 |
| M2 | 统计窗口：`bench_summary.json` 写窗口均值、p50、p95、p99，而不是最后一帧 | P0 |
| M3 | 基准模式：固定分辨率、关垂直同步、去帧率上限、丢弃预热帧，一条命令跑完出表 | P0 |
| M4 | **GPU 显存**统计：VMA heap budget / usage、按资源类别（贴图、render target、transient、buffer、上传区）汇总，进 summary 与编辑器面板 | P0 |
| M8 | **进程内存**统计：RSS / 峰值（平台计数）、堆分配按子系统归类（分配追踪），进 summary 与编辑器面板。与 M4 是两套口径，不合并；Apple Silicon 统一内存下两者共享物理内存，报告里分别列出并注明 | P0 |
| M5 | 压测场景：多点光源多投影体、大量网格、大 tilemap；固定相机路径，可重复 | P0 |
| M6 | 基准报告脚本：before / after 两份 summary 生成对比表（markdown） | P0 |
| M7 | 显存与进程内存优化（分别以 M4 / M8 数字为依据：transient 别名、上传缓冲复用、贴图压缩 / mip 策略等） | P1 |

### R — 渲染半成品与缺口

| id | 内容 | 优先级 | 归属 |
| --- | --- | --- | --- |
| R1 | frames-in-flight 1→2：只等当前 flight 的 fence、双槽资源真正轮转、延迟删除队列跟随 flight 数 | P0 | `render-view-family` M4 |
| R2 | 点光源阴影 GPU 剔除 + indirect 修稳并默认开启（含历史回归复测） | P0 | 新子计划 |
| R3 | CSM 多级 cascade 修稳并默认开启（稳定性、cascade 过渡、阴影抖动） | P0 | 新子计划（可与 R2 同一条阴影线） |
| R4 | RDG 编译缓存（拓扑不变跳过 compile）与 pass 剔除（无消费者的 pass 不执行） | P1 | `rdg-cache-dx` 或新子计划 |
| R5 | RDG transient 纹理帧内别名复用 | P1 | 同 R4 |
| R6 | 后处理补齐：SSAO 模糊、FXAA（P1）；TAA（需 motion vector 与 jitter，P2） | P1 / P2 | 新子计划 |
| R7 | 独立渲染线程：游戏线程产出帧快照，渲染线程录制与提交；前置 R1 与 `render-view-family` P3 的 `PreparedView` | P1 | 新子计划 |
| R8 | RHI 能力矩阵：capability 查询、降级路径约定（R9 / R10 的前置） | P1 | 新子计划 |
| R9 | bindless / descriptor indexing（能力开关 + 降级） | P2 | 同 R8 线 |
| R10 | async compute（独立 compute 队列，跨队列同步进 RDG；能力开关 + 降级） | P2 | 同 R8 线 |
| R11 | `rdg-cache-dx` P3–P5（Bloom 切片、资源容器按生命周期拆分、Slang 生成 descriptor layout） | P1 | `rdg-cache-dx` |
| R12 | `render-view-family` P2 / P3（命名收敛、`PreparedView` / ViewFamily compiler）；纯 2D View 不跑 3D stage | P1 | `render-view-family`、`rpg-prototype` 步骤 6 |
| R13 | `render-application-boundary` 剩余项 | P2 | `render-application-boundary` |
| R15 | R15a 已落地：延迟管线点光改走 SSBO 动态数组，取消每帧点光上限（`49d70331`，归 `shadow-and-light-line/`）；R15b 聚光灯待做（`LightPass` 光源数据加方向 / 锥角）；G3.9 依赖 | P0 | `shadow-and-light-line` |
| R14 | OpenGL 后端恢复（或其它低端后端），基于 R8 的能力矩阵 | P2（有真实需求再开） | — |

### A — 音频

| id | 内容 | 优先级 |
| --- | --- | --- |
| A1 | 音频接口（设备、声音资源、播放实例、总线音量）+ miniaudio 后端 + 音频组件 + 脚本 API（中立注册层） | P1（两个 demo 的 P0 体验依赖它，实际排在 demo 打包之前） |
| A2 | 自研混音器与空间化（衰减、声像、多普勒、流式解码），输出走 SDL3 audio stream，替换 A1 后端 | P2 |

### G2 — 2D demo（`rpg-prototype` 线）

| id | 内容 | 优先级 |
| --- | --- | --- |
| G2.1 | 已落地：相机 2D 字段在 `CameraComponent`；跟随留在 `FollowCamera.lua`。对话逐字在 `Dialogue.lua`，不进文本控件 | P0 |
| G2.2 | 存档 / 读档：`world.save` / `world.load` 写场景路径和 `Persist`。要留下的状态由脚本 `onSave` 写入。不做背包界面 | P0 |
| G2.3 | 对话分支、背包、任务、商店：页 `choices` 跳到 `next`；物品数量在 `Persist.items`；任务状态在 `Persist.quests`；`Shop.buy` 花硬币卖护符 | P0 |
| G2.4 | 内容：城镇摊位 → 房子里的罐子 → 回城买护符 → 井的结局。用现有城镇和房子，不另做迷宫图 | P0 |
| G2.5 | 打包冒烟已通过。通关录屏：`Engine/Saved/Automation/2d-rpg-playthrough/playthrough.mp4` | P0 |
| G2.6 | 纯 2D View 家族（随 R12） | P1 |
| G2.7 | tilemap 静态实例缓冲（`rpg-prototype` 步骤 5c 的触发条件满足时） | P2 |

### G3 — 3D demo（子计划 `3d-demo/`）

G3.0 盘点（2026-10-07，读代码核实）：渲染侧（CSM 最多 4 级、IBL、SSAO / Bloom、glTF PBR 材质、KTX2 转码）大体够用；差距在玩法层。物理只有 Static / Dynamic + 固定尺寸 box / sphere（不读缩放、局部坐标），接触监听未注册，无传感器 / 射线 / 角色控制器 / 脚本 API；`GltfImporter` 不读 skin / animation / 节点层级（只有 assimp 格式带骨骼），动画只能单 clip，`MAX_BONE_COUNT=64`；InputMap 只有数字量动作，无鼠标轴 / 摇杆 / 手柄；无跟随相机；无 prefab、世界计时器、存档、音频。

方案问答（G3.0）2026-10-12 收口：玩法定庭院 → 地下室探索解谜；工作项范围、波次、冲突面、素材调研与两个待用户确认项（目录名、素材选型）全部落进 `../3d-demo/plan.md`，G3 表不再在本文件维护。一眼版：

| id | 内容 | 状态 |
| --- | --- | --- |
| G3.0 | 子计划设计（问答 + 五件套） | **完成**（`../3d-demo/`） |
| G3.1–G3.7 | 物理组件 / 物理 Lua API / 角色控制器 / glTF 导入 / 动画 / 相机与输入 / 生成与计时器 | 未开工；波次与冲突面见 `../3d-demo/plan.md` §2 / §5 |
| G3.8 / G3.9 / G3.11 | 谜题内容 / 三区光照 / 性能叠加层 + 打包 + 录屏 | 未开工；G3.9 依赖 R15b + 聚光灯阴影（新增项）+ R2 + R3，G3.11 依赖 A1 + F5 |
| G3.10 / G3.12 | 编辑器物理 inspector（P1）/ 轻动作扩展（P2） | 不在本期 |

### U — GUI 与编辑器活跃线（初排，开工该线时复核）

| 线 | 优先级 | 理由 |
| --- | --- | --- |
| `ui-behavior-capabilities`（C1–C3 完成） | P0 | 2D demo 的背包 / 商店 / 对话 UI 依赖；归档等结论进 skill |
| `game-ui-script-framework`（S7 已落地，H9 仍 blocked_on_D7） | P0 | 2D / 3D demo 的模态界面依赖 |
| **S5 反射 + 脚本层整体规范化**（2026-10-08 用户拍板升级；子计划 `reflection-runtime/`，吸收原 `script-native-registry/`，S5.1 已入库）：开放 MetaValue + TypeOps 每类型行为表放 `reflects-core`（零依赖），五处消费方（序列化 / PropertyAccessor / 拷贝 / 编辑器检查器 / 脚本）的按类型 if 链收进 TypeOps；`Function::invoker` 收发 MetaValue，`ScriptValue` 与 `std::any` 外部 ABI 退场；最终成员视图下沉 reflects；动态注册带版本号与变更通知；脚本 native 剩余 9 个注册点在新 ABI 上迁移 | P1 | C3（Lua 调用热路径）与 G3.2（物理脚本 API，几十个函数）都建在脚本绑定上，必须排在两者之前 |
| `font-framework-convergence` | P1 | 文本逐字显示、CJK 显示质量 |
| `editor-undo-redo` | P1 | 编辑器工具叙事 |
| `gui-framework-editor-readiness`（Phase 8 移除 ImGui 双栈） | P1 | GUI 框架成熟度的核心证明 |
| `gui-invalidation-architecture`、`gui-style-system-convergence`、`gui-anchor-to-slot` | P1 | 剩余项少，收口成本低 |
| `gui-framework-editor-runtime-refactor`、`gui-kernel-ux-parity`、`gui-editor-structure` | P2 | 开放项多，与 demo 弱相关 |
| `source-layout-subtraction`、`editor-ui-grouping`、`display-compose-encoding` | P2 | 结构整理 / 语义尾巴 |

### GA — 纯 GUI app 线（已迁出）

2026-10-11 方向审查后迁至子计划 `../gui-app/`（五件套齐全：GA0 盘点结论、GA1–GA6 工作项、独立 worktree 构建约束、GA2r / GA3r 返工 checkpoint 都在那边）。状态一眼版：GA0 盘点完成、方案问答待做；GA1 完成（`2ee635a1`；大小写随 W5 `c377e0df` 收口）；GA2 完成（GA2r 场景按控件定位，随 gui-app T3 入库）；GA3 返工中（GA3r 共享基准会话，实现未提交）；GA4–GA6 未开工。

### D — 架构文档与吸收

| id | 内容 | 优先级 |
| --- | --- | --- |
| D1 | 模块分层与依赖图：从 xmake target 依赖自动生成，进仓库并在 CI / 脚本里可重生成 | P0 |
| D2 | 设计文档：脚本后端拆分（B2）、GUI 框架（retained / 失效 / 布局契约）、render graph；写的过程中把这三处不合理的地方重构掉 | P0 |
| D3 | 设计文档：渲染线程与帧时间轴（R1 / R7 之后）、音频、存档契约 | P1 |
| D4 | 吸收材料汇总：README、两段 demo 视频、性能报告、面试问答清单 | P0（最后一步） |
| D5 | 吸收笔记补写：方向审查发现已收口的线一份吸收笔记都没有——测量（`perf-baseline/`）、反射重构（`reflection-runtime/`）、2D demo（`rpg-prototype/`）、W3 / W4；按 §5.4 格式补齐，先补面试要讲的线 | P0 |

## 4. 依赖与波次

```
W1/W2/W3 ─┐
M1..M6 ───┼──► R1 FIF ──► R7 渲染线程
          │      │
          │      └──► R2/R3/R15 阴影与光源 ──► G3.9 关卡光照
          │
          ├──► R4/R5 RDG ──► M7 内存优化
          │
          └──► R8 能力矩阵 ──► R9 bindless / R10 async

U P0 (C2 → S4) ──► G2.3 系统 UI ──► G2.4 内容 ──► G2.5 打包
G2.1/G2.2 ────────┘
S5 (反射 + 脚本规范化) ──► C3 / G3.2
A1 ──► G2.5 / G3.11
G3.0 ──► G3.1 ──► G3.2/G3.3 ──► G3.6 ┐
G3.0 ──► G3.4 ──► G3.5 ─────────────┼──► G3.8 ──► G3.9 ──► G3.11
G3.0 ──► G3.7 ──────────────────────┘
各线收口 ──► D2/D3 ──► D4
```

波次（同一波内可并行；跨波按依赖）：

1. **波 1**：W1–W3；M1–M6、M8；G3.0 子计划设计（只出文档）；GA0 盘点、GA1；U 组 `ui-behavior-capabilities` C2。
2. **波 2**：R1、R2、R3、R15；G2.1、G2.2；`game-ui-script-framework` S7（已落地，H9 仍等 D7）；A1。
3. **波 3**：G2.3、G2.4；**S5（反射 + 脚本规范化，`reflection-runtime/`）→ C3 串行，均先于 G3.2**；G3.1–G3.7（引擎项，可多 worker 并行，按冲突面分配）；R4、R5、R6（P1 部分）；R11。
4. **波 4**：G3.8、G3.9、G3.11、G2.5；R7；R12；D1、D2；U 组 P1。
5. **波 5**（P2）：R9、R10、R6-TAA、R13、M7 余项、A2、G3.12、G2.7、U 组 P2、D3。
6. **收尾**：D4。

## 5. 执行规则

1. **开工即落子计划**：一条工作流开工时，先确定归属（已有线或新子计划目录），新目录要有五件套（plan / progress / todo / feature_matrix.json / session_checklist），并按 `../AGENTS.md` 的门禁问到 95% 把握再动手。本文件 `todo.md` 只记状态与指针。
2. **并行冲突面**：`AppLifecycle.cpp`、`RenderDeviceState*`、`RenderGraphExecutor.cpp`、`ScriptValue.h`、各 target 的 `xmake.lua` 同一时间只允许一个 worker 改；派发时写清每个 worker 拥有的文件。
3. **性能结论必须带数字**：M 组落地后，R / M7 / G2.7 的每个提交在 progress 里贴同一条基准命令的前后表；Windows 数字标注由用户回传。
4. **吸收笔记**：每条工作流收口时写 `absorb.md`（或子计划内同名节）：问题是什么、选了什么方案、放弃了什么、关键代码位置、面试可能被追问的 5 个问题和答案要点。D4 只汇总，不从零写。
5. **提交**：一个可验收目标一个提交，计划文件改动与代码同一提交；只按显式路径 stage；格式 `[module] message`。
6. **派发**：subagent 按 `../../skills/subagent-delegation/SKILL.md` 按线复用，每次派发带 `派发：` 声明。

## 6. 本文件的维护

- 子计划开工、收口、改优先级时，同步更新本目录 `todo.md` 与 `feature_matrix.json`，并在 `progress.md` 记一条。
- 若某项在子计划问答中被推翻或降档，在 §1 追加决策行，不删旧行。

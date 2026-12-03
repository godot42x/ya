# 支持面缺口的出口（29 条没有对应台账行的 lost）

来源：支持面对账 93 条里的 48 条 `lost`，按能力（不是文件名）与台账 join 后，29 条在台账里没有任何候选行。
本文件给每条一个出口：折入既有批次 / 建议做 / 最低优先。台账母表不改，因为支持面与功能台账是两条轴。

## 折入第 3 批（与 2D 采样同一片代码）

| 能力 | 出口 |
| --- | --- |
| `IndexedTextureSampling` / `IndexedTextureProfiles`（3 条） | 就是 626 的机制，第 3 批第 1 步一并落地 |

## 建议做（小，改善错误信息与审计面）

| 能力 | 为什么值得 | 落点 |
| --- | --- | --- |
| `ResourceFileIo::noteHostOpen` | 文件 IO 只有一个门，创作门打开宿主路径要有审计；与既有「虚拟路径唯一入口」规则配套 | `Resource/Core` |
| `LogGate`（每帧诊断 opt-in） | 现在没有机制，只有约定；每帧诊断一旦写进默认日志就无法读 | `Core` 日志 |
| `FSubmitOutcome` / `ESubmitStage` | 提交失败要具名到 Recording/Layout/SyncObject/Queue，与「具名拒绝」同一条纪律 | `RHI` |
| `inspectAsset` / `explainAsset` / `fingerprintFile` | 资产确定性 JSON 视图，排查与对账都用得上，纯离线 | `Resource` 工具面 |

## 建议做（中，要先确认今天的等价机制）

| 能力 | 先确认什么 |
| --- | --- |
| `AssetAddress` 出现次寻址（`Body#1`） | 今天 `AssetRef` 是否只能寻址到资产、不能寻址到资产内的第 N 个体 |
| `ResourceUsage`（`ERHIAccess` + `ImageUse` 意图表） | 今天 `ResourceStateTracker` 记 layout+access，但没有「意图 → layout」的单一映射 |
| `ImageLayoutLedger` 内容有效性 | 布局有了，缺「内容是否还配得上这个布局」（`EImageContentState`/`bSameLayoutHazard`） |
| `ShadowCacheSignature` | 阴影「重画是否同像素」的缓存键；今天靠什么判断免重画 |
| `DerivedTag` 单一派生枚举 | 今天是两套标记（`PrefabNodeComponent` + `CompanionInstanceComponent`），要不要收成一个 |

## 最低优先（保留，不 drop）

| 家族 | 条数 |
| --- | --- |
| 托盘（`GUITrayApplication`/`IGUITrayAnchor`/`IGUITrayContent`/Cocoa 实现） | 6 |
| HTTP 客户端（`IHttpClient`/Cocoa/fallback） | 2 |
| 平台应用与弹出面板（`IPlatformApplication`/`IPopupSurface` + Cocoa） | 4 |

托盘依赖平台应用与弹出面板，三者一起动，所以一起最低优先。

## 未归类（要先读代码才能定性）

`document_classes::declare/reflectedClassFor`（2 条）、`selectAnimationTakes` 丢弃单帧 targeting pose（1 条）。

## 第 0 批的回归发现

全场景矩阵复核顺带发现一个新缺陷（不属于找回）：GL 与 Vulkan 在 2D 调试三角形填充色上不一致，
天空/水面/山逐像素相同。已挂待办，与第 3 批同一片代码，届时一起查。
# 第 3 批：档位 profile 表与索引采样（2026-12-03）

台账 `626`（索引采样=一份契约 + 两种编码）与「能力位」合并成同一张表：两者是同一份事实，
分开做会造第二个真相。

## 形状（按用户 2026-12-03 的纠正修正过一次）

**一个二进制烘焙所有档，运行期按名字选**——Godot 的 renderer、UE 的 feature level 都是这个形状。

最初我把它做成了编译期宏（`option(ya_render_tier)` → `YA_RENDER_TIER_*`），那是错的：
换档要重新构建，等于把「档位」变成「构建变体」。已回退。

现在：

| 环节 | 实现 |
| --- | --- |
| 表 | `Render3D/Profile/RenderProfile.h/.cpp`，一档一行，**全部烘焙进每个构建** |
| 选档 | `selectRenderTier(name)`（启动期一次）；`--render-tier <name>`；未知名字具名拒绝并列出可用名 |
| 读档 | `currentRenderProfile()` / `currentRenderTierName()` |
| 可观测 | 启动打一行 `[render] tier='…' indexEncoding=… indexBits=…` |

## 字段：不写魔法数

| 档 | 索引编码 | 索引位宽 | 顶点上限（推导） |
| --- | --- | --- | --- |
| frontier | `Uniform32` | 32 | 0xFFFFFFFF |
| compatible | `RebaseOffset` | 16 | 65535 → 16383 四边形 |

批容量不是独立维护的数字，是 `maxBatchVertices() = 2^indexWidthBits - 1`：**档位不能声称索引能命名的
范围之外的东西**。上一版我拍了 65536/16384 两个数，没有任何推导依据，已删。

## 仍符合 RENDER-DEP-01

运行期切档**不等于**绘制路径上按档分支：选档在启动期一次，之后 pass 集合与变体在构造期定下来，
共享层的 pass 里不出现 `if (tier == ...)`。判据不变：共享层 grep 不出按档位分支的运行时 `if`。

## 验收（已跑）

| 判据 | 结果 |
| --- | --- |
| 同一二进制切两档，二进制不变 | 切档前后 `ya-runtime` 哈希都是 `3a9524c1df33bd9d` |
| 两档都真的选中 | 启动行分别打 `tier='frontier' indexEncoding=0` / `tier='compatible' indexEncoding=1` |
| 拼错名字具名拒绝 | `--render-tier frontir` → `not a tier; expected frontier, compatible` |
| 未知名字不改当前选择 | `AnUnknownTierIsRefusedAndKeepsTheCurrentSelection` |
| 批容量由位宽推导 | `TheBatchCeilingFollowsTheIndexWidth` |
| 行为未变（本步不含行为改动） | 三张图（frontier / compatible / 不带 flag）哈希都是 `8c56ebb1a01a` |

**关于「三张图相同」**：这是当时的设计内结果，不是开关没生效——`indexEncoding` 那时还没接到批处理。
档位确实被选中的独立证据是那行启动日志，不是图片。`7aae375c3` 之后 `indexEncoding` 已进批处理，两档才会产生差异。

## 下一步（未做）

1. **档位接到 GUI host**：`FGUIWindowHostConfig::screenIndexStrategy` 仍取默认值，只有 `RenderRuntime`
   把档位交给了 `ScreenDrawPipelines`。编辑器与所有 GUI 窗口因此仍走 base-vertex 路径，
   `--render-tier compatible` 对 2D 绘制等于没选档。
2. 表里补 pass 集合与着色器变体字段（现在只有编码与位宽）。
3. web 档位落地时**成为这张表的一行**，不另起选择器（`--ya_capability=gles3` 现在只是 configure 参数、
   C++ 无人读取）。
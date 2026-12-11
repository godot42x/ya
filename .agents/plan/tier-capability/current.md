# 渲染网关线：进度对齐（2026-12-04）

## 本轮已落地

| 提交 | 能力 | 状态 |
| --- | --- | --- |
| `92b1e8773` | 材质池拒绝语义：`planPoolCapacity` 返回决策，prepare 决定、execute 服从，越界访问变具名拒绝 | 完成 |
| `9b5752b8c` | 第 3 批方案落盘 | 完成 |
| `501dab1bb` | `RenderProfile` 表 + 运行期按名选档（一个二进制烘焙所有档） | 完成 |
| `7aae375c3` | 档位驱动索引寻址策略；能力位挪到构造期读一次 | 完成 |
| 本次索引采样收口 | `RenderCapabilities::indexedTextures` + 生成器/profile 表 + 三个 sprite shader 的 `sampleIndexedTexture`；容量与编码在 init 选一次 | 完成（2026-12-11，见 `plan/screen-2d-indexed-table.md`） |

配套文档提交：`a4b9de404`（宏归属规则进构建 skill）、`9b5752b8c`（方案）。

## 关键事实（判据留在提交正文与 `.agents/plan/tier-capability/plan.md`）

- 同一二进制切两档，`ya-runtime` 哈希不变（`3a9524c1df33bd9d`）。
- 启动行证明选中的是哪档：`tier='compatible' requiresBaseVertexDraw=false deviceBaseVertexDraw=true`。
- 拼错档名具名拒绝：`not a tier; expected frontier, compatible`。
- `RenderProfileTest` 6 例 + `ScreenBatchIndexBaseTest` 5 例通过。
- 档位决定管线：`RenderProfile::pipeline` 一行一值（`frontier` → `Deferred`、`compatible` → `Forward`）。AssetClosure 帧 20（固定 dt）`frontier` 得 `471033140cfa`、`compatible` 得 `8c56ebb1a01a`，与显式 `--pipeline deferred|forward` 的基线逐一相同 —— 档位不再只影响索引编码。
- 设备比档位更有发言权：`frontier` 在无 compute/SSBO 的 `opengl` 上退回 `Forward`，启动打一行 WARN（`opengl + frontier` 实测）。档位拒绝仍只针对 `requiresBaseVertexDraw`。
- 12-03 review 的 6 条已逐条复核结案（2 条前提不成立），结论与落点见 `.agents/review/2026-12-04-review-followups-verification.md`。
- 档位概念止于游戏引擎：`ScreenDrawPipelines` 只收「索引怎么寻址」这一个偏好，`bBatchLocalIndices()` 是「偏好 && 设备能力」的唯一答案；设备没有 base-vertex 绘制就折进索引，不报错。GUI 应用没有档位，定不下档位时由设备决定。档位本身跑不跑得起来由 `RenderRuntime` 在档位表所在的层拒绝。

## 未做 / 被推到后面的

| 项 | 为什么没做 |
| --- | --- |
| 档位表补 shader 变体字段 | 已由索引采样收口回答：两端的 Slang 都在运行时按 define 编译，define 进入模块身份与缓存键，profile 不需要生成期变体。ESSL/WebGL2 通道仍缺，但不再是这条的阻塞 |
| web 档位接入这张表 | `--ya_capability=gles3` 目前只是 configure 参数，C++ 无人读取；等 wasm 档位真正落地时作为一行加入 |
| 材质池方案 B（`MAX_CAP` 变能力位）、C（frame-local 紧凑槽位）、D（全局材质表） | 评估已写，B/C 与档位表一并设计更合适 |
| `ya-render-2d` 改名（`render-ui` 等） | 用户 2026-12-04 决定：只作 proposal，收益不大，等空闲再做 |
| `TextureTableBatch` 下沉共享层 | 与改名同源，一起等 |

## 结案（派生，不加字段）

**档位表的 pass 集合**不再加一个独立字段（2026-12-12）：表已经用 `pipeline` 指名 pass 家族
（frontier → Deferred，compatible → Forward），`deviceCanRunPipeline()` 回答「这个设备能不能跑
该家族」（deferred 需要 compute + SSBO，forward 两者都不需要），`renderTierRefusal()` 回答
「档位自身的前置是否成立」。再维护一份 pass 名单是第二权威，会与 pipeline 实现漂移；现有
`RenderProfileTest.EachTierNamesItsPipeline` 与 `ADeviceWithoutComputeOrSsboCannotRunTheDeferredTier`
就是这条派生答案的门禁。compatible 侧的结论保持为：forward only、无 deferred、无 compute 光。

## 下一步候选（按建议顺序）

1. 脚本与托盘应用（用户 2026-12-11：先于 GUI/打包/网络）。
2. **台账剩余 183 行 pending 的下一批**：上一批（第 4 批工具链）三行全结案，可以再挑一批低耦合的。
3. **636 / 647 / 648** 三条留 pending 的：分别卡在“改布局要配截图”、“落点类型定义”、“音频 loop 定性”。

## 命名 proposal（归档，不排期）

`ya-render-2d` 与 `ya-render-3d` 的名字按维度描述，而两层的真实区别是「坐标由谁决定」：
屏幕像素（布局定位、不参与深度）与世界坐标（场景/相机定位、参与深度）。

- 首选：`ya-render-2d` → `ya-render-ui`，`ya-render-3d` 不动（19 个文件 vs 60 个）。
- 对称方案：`render-ui` / `render-world`（多改 60 个文件、约 300 处 include，不推荐）。
- 批处理层：`TextureTableBatch` 下沉为独立 `render-batch`。

判据：两个名字要能直接回答「这段几何该进哪个」，而不是让人先想它是 2D 还是 3D。
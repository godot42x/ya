# 12-03 review 的逐条复核（2026-12-04）

2026-12-03 那份 review 是对当时快照的审查。2026-12-04 在 main 上逐条复核，结论如下。
记这份是因为**有 2 条前提已经不成立**：照旧文改会改错方向。下次读到同类条目，先按这里的
「复核结论」对一遍当前树，再动手。

| 条目 | 复核结论 | 落点 |
| --- | --- | --- |
| 档位没接到 GUI host，编辑器 2D 走默认策略 | **不成立**。编辑器与所有窗口共享 `RenderRuntime` 按档位初始化过的那套 `ScreenDrawPipelines`；GUI 应用本身没有档位概念，只用「索引怎么寻址」一个偏好，设备不支持 batch-local 就折进索引 | `1231419de`（并撤回 `a0ec5b643` 的拒绝分支） |
| 档位不被设备支持时应初始化失败而非断言 | **成立**。原检查排在 `runtime->init` 之后，早于它就在 batcher 的断言里 trap；`failStartup` 给出退出码 2 | `04d865495` |
| `pendingTextureLoadCount` 漏计材质纹理解码 | **部分成立**。材质贴图走 batch-memory 队列（本就计入）；漏的是 `loadTexture` 单纹理异步路径 | `969c3151c` |
| GL mip 兜底不会真正降级（`outMipLevels` 无调用方） | **不成立**。`uploadImageResource` 传了参数并按真实层级重建 view；其余三个上传点不生成 mip | 无改动 |
| `holdAdvance(true)` 没补到 CLI 路径 | **成立**。配置文档路径冻结、命令行不冻结；已收敛到 `App::init` 一处 | `cc3859e4c` |
| 尾换行 / 材质池每帧 `YA_CORE_ERROR` / `planPoolCapacity` 溢出 | **两项成立、一项不成立**：溢出不可达（`MAX_CAP=2048` 先于翻倍拒绝），另两项已修 | `be46c67d6` |

## 复核方法

每条都先找「谁是唯一决定者」，再确认那条路径是否真的到达：

- 档位：`RenderProfile` → `RenderRuntime` 拒绝 → 折成索引偏好交给 `ScreenDrawPipelines`；`bBatchLocalIndices()` 是「偏好 && 设备能力」的唯一答案。
- 截图稳定性：`resetClocks()` 在 settle 时归零动画时钟，`--fixed-dt` 固定每帧步长，所以钉帧相位不依赖加载时长；`holdAdvance` 只负责「加载期不推进」。
- mip：唯一请求 GPU mip 的路径是 `uploadImageResource`，它同时是唯一消费 `outMipLevels` 的地方。

## 未覆盖

档位拒绝分支、单纹理异步解码的计数、材质池越界日志都没有可复跑的场景：本机设备有 base-vertex 绘制，
示例场景不触发单纹理异步路径，也没有 >2048 材质的绘制。这三处只验证了成功路径与编译期。
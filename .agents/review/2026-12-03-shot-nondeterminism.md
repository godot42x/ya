# 截图不确定性：根因与处置

2026-12-03。触发：全场景矩阵里同后端同帧两次不一致。最终形态：**先等场景全稳定，再从稳定点起算 N 帧**。

## 三个叠加的原因（按发现顺序）

1. **动画时间取自墙钟**：`App::run` 用 `steady_clock` 算 dt，而 `Skinned.gltf` 带自动播放的 `Animation/Wave`，
   于是「帧 20」的相位取决于启动到该帧经过的真实时间。
2. **截图门控在等「场景稳定」**：先等 `hostTick >= frame`，再等连续 5 帧稳定，实际截图落在 N+5 之后，漂多少看当时稳不稳。
3. **稳定判据本身缺项**：移植前的版本有 5 项（skybox / envLighting / mesh / terrain / **texture resolve**），
   main 只剩 4 项——纹理 decode 那一条在移植时丢了。而 decode 走 `TaskQueue`，窗口真实存在：
   模型先于材质纹理 resolve，落在中间的截图会记录一个不会回来的状态（该实现注释里实测单个道具 ~8/255 整帧差）。

## 修法

| 项 | 做法 |
| --- | --- |
| 时钟 | `--fixed-dt`：每帧 dt 钉成定值（钉在帧限流与 bench 修正之后） |
| 门禁 | 补回 `hasPendingTextureResolve()` → `AssetManager::pendingTextureLoadCount()`（`AssetTextureManager` 的在途 batch 计数） |
| 相位 | `--screenshot-strict-tick`：先等全稳定（连续 `settleTicks` 帧 5 项全真），记下 `settledTick`，再从这里起算 N 帧 |
| 动画 | 稳定那一刻 `resetClocks` 把每个 animator 的 `_time` 归零（载入期 `holdAdvance(true)` 冻结），于是 `pose = N × dt` |

## 验收

| 判据 | 结果 |
| --- | --- |
| Vulkan 同帧 3 次 | 3/3 同一内容哈希 |
| OpenGL 同帧 3 次 | 3/3 同一内容哈希 |
| 门禁自检（未稳定时不截） | GL 第 20 帧曾因 `environmentLighting=true` 具名失败——证明旧做法会截到半成品 |
| Vulkan 在 GL 失败的那一轮 | 无该报错（它先稳） |

## 遗留

时间权威仍待收口（`plan/time-authority.md`）：dt 有三处写入者且无上限夹紧——运行期动画跳帧问题，不是截图判据的阻塞。
旧截图基线作废（截图的帧语义已变），矩阵需重拍。
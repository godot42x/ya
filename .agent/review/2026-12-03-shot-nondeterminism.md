# 截图不确定性：根因与处置

2026-12-03。触发：全场景矩阵里同后端同帧两次不一致。

## 根因（已确认）

帧的 dt 来自墙钟（`App::run` 用 `std::chrono::steady_clock`），而场景里的 `Skinned.gltf` 带一个自动播放的动画子资产 `Animation/Wave`。
所以「帧 20」对应的动画相位由**进程启动到该帧实际经过的时间**决定：两个进程到同一帧的墙钟相位不同，蒙皮姿态就不同，三角形的边缘随之亚像素位移。

这解释了全部观测：填充色稳定、只有图案边界与轮廓在动；静态场景（`SurfaceState`）0 差异；帧 1 与帧 20 的不稳量级一样；两端都有（同一个时钟源）。

## 处置

运行时新增 `--fixed-dt <秒>`（`AppAutomationOptions::fixedDeltaSeconds`）：`GameRuntimeTickOrchestrator::iterate` 在**帧限流与 bench 修正之后**把 dt 钉成该值——
位置必须在这里，因为 `FPSControl::update(dt)` 会把睡眠修正加回 dt，入口处钉会被它覆盖（第一次就是这么失败的：三次里两次相同、一次不同）。
`ya shot` 默认传 1/60，并暴露同名参数；`--fixed-dt 0` 保留墙钟（真实运行想要的）。

## 验证

| 场景 | 后端 | 处置前 | 处置后 |
| --- | --- | --- | --- |
| `AssetClosure` 同帧 20，三次两两 | Vulkan | 41124 / 33757 / 20590 | **0 / 0 / 0** |
| `AssetClosure` 同帧 20，两次 | OpenGL | 19516 | 0（另有一对 24748，见下） |
| `SurfaceState` 同帧 20，两次 | Vulkan / OpenGL | 0 | 0 |

## 未收口：GL 残余

GL 在 `AssetClosure` 上**间歇**不稳：同一对参数跑两次常常是 0，但偶尔 24748（约 1/2），静态场景则始终 0。
间歇而非稳定偏移，指向**竞争**而不是时钟：GL 没有 SSBO，调色板走 `SceneSkinningCache::resolveTexels` 的纹素图路径（`R32G32B32A32_SFLOAT`，`TransferDst`），
而 GL 的 `Buffer::flush` 是 no-op、传输落在 unmap。下一步是查这条上传与首个读取之间的同步点，而不是继续怀疑动画时钟。

## 影响

- Vulkan 侧现在可以拿「逐像素相同」当判据；GL 侧在残余收口前不能，只能拿「量级对比」并用多次运行取众数。
- 索引采样第 3 批的零变化验收：Vulkan 可做，GL 要等这条收口。
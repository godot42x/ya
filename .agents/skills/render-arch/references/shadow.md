# 阴影链路（directional / point / spot）

只写"改阴影时一定会踩到"的约定；具体实现看代码，这里不复制符号签名。

## 图集分层

单张深度图集，层号是三方共享的契约：

| 层 | 用途 |
| --- | --- |
| `0..5` | 级联预留（`MAX_DIRECTIONAL_CASCADES` = 4，预留 6） |
| `6..41` | 点光 cube 六面（6 盏 × 6 面） |
| `42..45` | 聚光灯光锥切片（`MAX_SHADOWED_SPOT_LIGHTS`） |

着色侧**必须**用整张图集的视图（`ShadowRuntimeState::shadowSamplingIV`）。曾经的 4 层级联视图
只能读到级联层，读聚光灯层会静默落到 layer 0，表现为"整屏全阴影"。

## 级联几何：只由投影与分割比决定

级联半径 / near / far / 分割**不能**来自世界空间反投影的角点：世界坐标越大浮点误差越大，
再叠一层量化（曾经的 `ceil(radius*16)/16`）就会在"只转头"时让 texel 尺寸跳一档，阴影边缘抽动。
形状应当由 `CameraFrustum::fromProjection`（投影矩阵解出 near/far 与 tanX/tanY）与分割深度算出，
回归测试见 `DirectionalShadowMathTest.PureCameraRotationCannotReshapeACascade`。

## 方向光的朝向由实体 Transform 决定

`DirectionalLightComponent::_direction` 是**回退值**：实体只要有 `TransformComponent`，
就取它的 forward 作为光照方向（这样 gizmo 才能驱动太阳）。两者冲突时 `_direction` 被忽略，
提取侧会打印一次 `directional light ignores its authored direction` 警告。
排查现象：地面（水平面）全黑而墙面正常 ⇒ 光其实是水平的。

## 预算与开关

- 方向光：`directionalCascades`（1 = 单张图，2..4 = CSM）、`directionalCascadesEnabled`、`directionalStableFit`。
- 点光：`maxPointLightShadows`，每盏吃 6 张面；indirect 顶点路径按"每个 (batch × face)"分桶，
  剔除切片容量由帧内最大 batch 决定，不再是常数。
- 聚光灯：`spotLightShadowsEnabled` + `maxShadowedSpotLights`，每盏吃 1 张切片，与点光预算**分开**。
  槽位由 `collectSpotShadows` 唯一决定，阴影 pass 与光照 UBO 都调它。

## 预算之外的灯

`farPlane = 0` 是"这盏灯没有阴影图"的运行时门（着色侧据此跳过采样）。新增灯光类型时，
没有入选预算的实例必须写 0，否则会去采样别人的切片。

## 深度编码

- 级联：写硬件深度，采样比 `projCoords.z`。
- 点光面 / 聚光灯切片：写 `distance / farPlane`，采样比同一口径的线性距离。

两种编码不能混用；把聚光灯接进点光通道就是因为两者口径相同才成立。

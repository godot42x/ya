# 定向光阴影稳定性：oldmain 终版 vs 当前主线（2026-11-24）

对账对象：`oldmain` 分支 tip（`99298b738`，最后一笔阴影提交 `6b1a5d987`）。
依据：oldmain 自己的复盘 `.agents/memories/shadow_stable_fit_four_layers_of_jitter.md`，
以及 `DirectionalShadowMath.cpp` / `ShadowBias.slang` / `ShadowSlack.cpp` 的终版源码。

## 结论先说

oldmain 把「相机旋转时阴影抖」拆成四层独立缺陷，四层都在同一个函数里。我们逐层对过：
前三层与第四层已经等价解决，缺一条守卫，另有一整套 bias 契约没吸纳。

## 四层根因逐条对账

| # | oldmain 的缺陷 | 我们现在的做法 | 状态 |
|---|---|---|---|
| 1 | 深度轴取当帧 8 个角点的 min/max，near/far 随帧变 | 窗口 = 投影物沿光轴实测范围（8267e71aa），只依赖投影物 | 等价 |
| 2 | 量化了恒为 0 的窗口中心，等于空转 | 对相机在光空间基上的坐标取整（c0f127579），旧代码同样量化的是 0 | 等价 |
| 3 | 吸附前后各调一次 lookAt，旋转矩阵被重算产生漂移 | 只调一次 lookAt，旋转从矩阵取，之后只改平移列 | 等价 |
| 4 | 级联中心 = 8 个视锥角点平均值，随相机朝向移动 | 盒子挂在相机位置，半径取切片包围球，与朝向无关 | 等价 |

额外一条：光空间基按方向缓存时键必须含 worldUp（方向接近垂直时 worldUp 从 Y 换 Z）。
我们不缓存旋转——lookAt 的旋转只由 direction 与 worldUp 决定、与 eye 无关，逐帧重算逐位相同；
但将来若加缓存，这条必须照做。

## 四层之外，我们缺的东西

### 1. bias 契约（oldmain 六笔，我们零笔）

oldmain 终版：Common/ShadowBias.slang + C++ 镜像 ShadowSlack.cpp，两条律

    directionalDepthSlackWorld(biasTexels, texelWorld) = biasTexels * texelWorld
    directionalSlackShaping(NdotL)                    = lerp(1.5, 1.0, clamp(NdotL))
    directionalNormalOffsetWorld(normalBiasTexels, texelWorld) = normalBiasTexels * texelWorld

texelWorld = 2*radius/resolution，是世界单位的纹素宽度；bias 与 normalBias 都以纹素为单位
（默认 0.05 / 1.5），配置边界 clamp（bias [0,4]、normalBias [1.5,8]）并一次性告警。

我们现在：slack = biasTexels * (1/resolution) * lerp(3.0, 1.0, ndotl)，normalBias 是世界单位常数。
差异三条：

- 纹素宽度：我们用归一化 1/res，乘出来是深度窗口的比例；oldmain 用世界宽度。我们的写法天然随级联
  等比缩放，没有 oldmain 那个「0.2 世界单位在 c0 是 1.7 纹素、c1 是 0.17」的毛病。数值不必照搬，
  但单位要在命名与注释里写死。
- 掠射系数：我们用 3.0，oldmain 终版是 1.5（他们曾把 lerp(1.5,1,NdotL) 抄在七处，最后收敛成一个函数）。
  该统一并说明依据。
- normalBias：世界单位常数，跨级联差 10 倍。该改成纹素 × 该级联 texelWorld。

### 2. 缺一条守卫（已补）

oldmain 点名：「喂真实 caster 范围 + 多朝向纯旋转」的用例必须自带，否则等于换了实现没换守卫。
我们原来只有单朝向的窗口用例，本次补 DepthWindowDoesNotFollowTheCamera：同一份投影物范围、
相机平移五个位置，断言投影物两端始终落在深度窗口内。

### 3. 架构差异（不吸纳，已判废）

- 静态阴影缓存（ShadowCacheSignature 等）：判废，理由见主计划文档。
- 一图一类的 atlas / cube array / spot slice / 间接剔除：属于 oldmain 的 RenderGraph 改造，与抖动无关。

## 下一步

1. normalBias 改成纹素语义（× 该级联 texelWorld），shader 按级联取 texelWorld。
2. 掠射系数 3.0 → 1.5，用 A/B 定值。
3. 两条落完再做一轮「相机原地转 + 小步平移」的画面验证。

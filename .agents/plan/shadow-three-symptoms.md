# 阴影三类现象：抖动 / 半屏闪烁 / 爬行

记录当前基线（`7ff3fea7f`）下，三类现象各自的根因、已被哪个提交覆盖、哪些仍未覆盖。

## 当前基线

```
7ff3fea7f  [render] 同一张图的两个 import 之间要有边，级联才不会读到上一帧
f5b5ca62a  [render] 方向光阴影的深度偏移按级联自己的深度窗口换算
37b292b8a  [misc] 干掉 AI 在 tick 里面留的日志
```

两个提交的覆盖范围（实测确认）：

| 现象 | 根因 | 基线是否已修 |
|---|---|---|
| 阴影完全不可见 | bias 单位错（`1/resolution` 当归一化深度） | 已修 `f5b5ca62a` |
| 半屏闪烁 / 远级联读陈旧数据 | 同一张图的两个 import 之间没有依赖边 | 已修 `7ff3fea7f` |
| 爬行（相机亚纹素） | 盒子锚点每帧跟着相机连续移动，贴图落在不同亚像素 | 已修 `c0f127579` |
| 抖动（窗口随投射物伸缩） | 深度窗口长度随可见投射物变化 | 未修 |

两种爬行**根因不同**，不要合并判断：

- 相机亚纹素爬行：锚点没真正吸附纹素网格（早期实现对零取整，`floor(0,0)` 恒为 0，等于没吸附）。`c0f127579` 改为吸附相机在光空间基上的坐标，亚纹素移动不再改变原点；`a131f12e8` 补了窗口守卫与 oldmain 逐条对账。
- 窗口伸缩抖动：`buildCascades` 仍是 caster 驱动窗口（`grep windowMin|snappedX` = 0），窗口长度随可见投射物变化，所有深度按新刻度重新量化。

第二条的候选实现仍未落地，留在 `refs/backup/pre-reorder`（`48f249449`，已核对 ref 与 commit 均存在，且不是 HEAD 的祖先）。

## 一、阴影完全不可见

**根因**：`bias` 从「世界空间深度偏移」改成了「级联归一化深度窗口的比例」，但着色器仍按 `biasTexels * (1/resolution)` 计算。这个换算只在深度窗口恰好 1 个世界单位时成立；实际窗口是几十到几百个单位，同一个数值代表的深度偏移被摊薄到无法遮挡任何东西。

**判据**：开启与关闭阴影的帧逐字节相同。实测 `bias=0.1` 时帧大小 2834060 B，与 shadows-off 完全一致；改成 `0.000419` 后恢复 2841652 B。

**修复**（`f5b5ca62a`）：

- `directionalSlackDepth` 用 `texelWorld / depthRange`，一个纹素在任何窗口下都是同一个纹素
- 新增 `ShadowSettings::directionalBiasTexels`（默认 2 纹素）+ `render.deferred.shadow.directionalBiasTexels`，clamp `[0.25, 32]`
- `CascadeData::depthRanges` 产出并上传为 `cascadeDepthRange`
- 点/spot 阴影保持原语义：两类阴影窗口不同，共用一个值正是偏移消失的原因

## 二、半屏闪烁 / 远级联读陈旧数据

**根因**：级联 pass 写逐层 import `DirectionalShadow.Depth.{i}`，光照 pass 读整组 import `BasicShadowMap.Directional`。图按 `RGTextureHandle` 追踪，两个 import 是两个句柄，于是：

- 没有 Cascade→Light 依赖边（修复前 18 条，修复后 44 条）
- 顺序由 Kahn FIFO 按链长决定，Light 恰好插在 Cascade1 和 Cascade2 之间
- 层 2/3 仍处于上帧 finalize 的 `ShaderReadOnly`，连布局屏障都不发，验证层不报

**现象对应**：只有远级联抖；相机静止时两帧图一样所以不可见；抖幅正比于每帧相机位移（快摇更重）；屏幕上远级联那一半全错、近级联那一半对 —— 这就是「半屏闪烁」。2 层时 Cascade0/1 都在 Light 之前，所以不复现；这也是上一轮「2 层测出已修复」的失效原因。

**修复**（`7ff3fea7f`）：`subresourceRangesOverlap` + `importedBackingImage`，把访问记录额外按 `const IImage*` 建索引，两个 import 落到同一张图时就能连边。

## 三、抖动 / 爬行（未修）

**根因**：深度窗口取投射物沿光轴的实际跨度，eye 贴着最近投射物。可见投射物一变化窗口就伸缩，而窗口正是把世界深度映射到 [0,1] 的那个变换 —— 它一动，所有深度值按新刻度重新量化，阴影边界每帧轻微位移。静止帧看不出来，相机一平移就成片抖。

**为什么和第二类不同**：第二类是「读到上一帧的图」（间歇性、成片错），第三类是「本帧数据但刻度每帧变」（连续性、细密抖）。两者都在运动时显现，容易混为一谈。

**未落地的候选**（备份 `48f249449`）：

- `fitCascade` 吸附 eye 三个光轴方向（只吸附横向原点不够：深度项由同一 eye 导出，仍随相机滑动）
- `buildCascades` 用相机相对固定窗口（上游 3r、下游 r），仅当投射物更窄时裁剪
- 窗口两端量化到同一纹素网格

**代价**：窗口长度固定与「覆盖所有投射物」不能同时成立。近级联不再覆盖远处投射物，远处由粗级联覆盖。

### 已知残留：`csm_shake` 第 18→19 帧的一次 2 px 偏移（未定因）

现象：edge track 步长整段 `-6`，只在第 18→19 帧出现一次 `-4`（加速度 `+2/-2`）。

已排除：

- 不是跟踪器抖动：4 个不同行带（700/768/836/900 起）都在**同一帧**出现偏移，只是幅值不同（`-4`/`-4`/`+2`/`0`）。
- 不是级联切换：单级联配置（`directionalCascades=1`）复现同样的 `-4`。
- 不是相机键插值：该处 yaw 是均匀 `+3°`/帧，无转折。

尚未定因。抖动判决给 SMOOTH 是正确的（单帧、无反转），但它说明「边缘轨迹平滑」还不能推出「这一帧的阴影位置正确」。

## 判据现状

工具链已入库（录制与测量随 `fa84662ee`，序列与场景资产同批）：

- `./ya sequence HelloMaterial record --scene <abs> --sequence <abs> --out <dir> --config <cfg>` 把 4 级联钉进录制
- `./ya shadow analyse --frames <dir> --still-floor <x>` 判抖动
- `./ya shadow ab --a <坏> --b <好> --expect-signal`，自带双向自检（差异=0 且录制静止 → REFUSED）
- 有效基线 `caster_move.sequence.json`：Box_Cascade3 每帧在 x 轴 -6/-2 跳变，相机光源全静止

门禁：`./ya lint --stage all --only shadow-jitter-verdict`。该行按 `test_*.py` 推导为 `suite` 类型，和 `commit-gate-selftest`、`docs-index-selftest` 一致，**不在默认 `--stage static` 里**；不加 `--stage all` 会报 `unknown check`。

### 判据的适用边界（已实测，2026-11-27）

用真实坏样本做的敏感性检验，`csm_shake` / `ShadowCascadeFarther` / 4 级联 / 4096：

| 对照 | `shadow ab` 差异 | edge track 步长 | 结论 |
|---|---|---|---|
| 好 vs 好（自身重复） | 0 px，motion 6.008 | `-6` × 30 + 一次 `-4` | 负对照成立：零差异不是静止造成的 |
| 好 vs 坏（回退 `7ff3fea7f` 的 RenderGraph 边） | 49 px peak | 与好样本**完全相同** | 正对照成立，但 **edge track 对该类缺陷不敏感** |

两条结论：

- 半屏闪烁 / 陈旧级联这一类，判据用 `./ya shadow ab`（逐帧像素差 + 静止对照），不要用 edge track。
- edge track 的固定行带（默认 `height*1/2`，宽 1/40）可能完全不含受影响的阴影；它至今只在「边缘轨迹是否来回跳」这一件事上被证明有效，不能泛化成「阴影是否正常」。

因此三态判决（SMOOTH / JITTERY / REFUSED）只对抖动（反转）负责；把它当渲染正确性的总判据就是假绿。

### edge track 抖动判据（已接上）

`./ya shadow analyse` 现在给出 `jitter: SMOOTH | JITTERY | REFUSED` 三态判决。

判据不看"边缘动了多少"，只看**它是否来回跳**：

- 一阶 `steps[i] = pos[i+1] - pos[i]`：位移
- 二阶 `accelerations[i] = steps[i] - steps[i-1]`：加速度
- 匀速平移 → 加速度恒为 0；抖动 → 加速度符号反复翻转

判红需同时满足两条，缺一不可：

1. 加速度峰值超过噪声底 × 5
2. 反转次数 ≥ 3

单条不足以防误判：只有峰值没有反转 = 单次毛刺（级联切换、掉帧）；只有反转没有峰值 = 噪声内抖动。

**噪声底必须实测**：用 `--still-floor` 传静止录制的加速度峰值。不传则 REFUSED（退出码 2），不猜。这条是上一轮假绿的直接教训——没有对照的"已修复"没有意义。

实测（4 级联 / 4096 / ShadowCascadeFarther）：

| 录制 | 反转 | 峰值 | 判决 |
|---|---|---|---|
| `csm_still`（静止） | 0 | 0.00 | SMOOTH（噪声底） |
| `csm_shake`（摇镜） | 1 | 2.00 | SMOOTH |

`csm_shake` 的加速度序列是整段 `0.00` 中间一次 `+2.00 -2.00`，即单帧毛刺后回到稳定 `-6px/帧`，不是持续抖动，判 SMOOTH 正确。

门禁：`./ya lint --only shadow-jitter-verdict`。10 个用例覆盖双向（6 绿 3 红 1 拒），并做过破坏性自检——禁用反转判断后门禁确实判红。

**关键限制**：现有基线证明的是「远级联读陈旧数据」（第二类），表现为阴影位置错，不是抖动幅度。要判第三类抖动，需要录制**已知抖动**的版本作对照；当前 HEAD 上没有这样的版本。


# 阴影运动抖动：先造闭环，再谈修复

优先级：高于任何“移植 oldmain / 调参”类派发。未完成第 1、2 步前，任何“已修复”结论无效。

## 为什么

上一轮“抖动全消失”是 2 层 CSM 下测的，2 层不复现。根因不是判断失误，是观测链有洞：

- 录制产物不记录生效配置（frames.jsonl 只有相机），所以没人能事后发现层数不对。
- 探针从没在已知坏的版本上判过红，所以它“绿”不代表任何东西。

## 已知坏（用户确认，oldmain 无法编译，不再当已知好）

基线 = 当前工作树，CSM 4 层。三个必须由 agent 自己判红的现象：

- S1 前后移动（dolly）：较远处的影子原地抖动。序列：csm_slow、csm_pingpong_far。判据：远级联区域的世界体素 flicker。
- S2 快速摇镜（yaw/pitch 振荡）：抖动。需新序列 csm_shake。
- S3 快速摇镜时半屏闪烁。判据：逐帧“亮度偏离自身时间中位数的体素占比”出现尖峰。半屏级是同步/资源竞争的形态，离线逐帧等 GPU 的录制很可能抹掉它，必须有实时节奏录制。

没有外部已知好：探针标定改用“静止相机”对照（同场景同配置，相机不动的 sequence 必须判绿）和“单层”对照。

## 当前状态（2026-11-25 20:30）：基线已找到，画面级证据成立

**关键结论：之前所有“修复前 vs 修复后”的录制对比都无效。** 原因是那批录制用的序列根本没有把阴影通道动起来。

### 为什么之前测不到（两个假设都被实测否掉）

- 假设“录制节拍导致位姿错位”：实测 80 帧在 --exit-after-frame 30 内就录完，位姿确实每 tick 推进一次，**不是** ≥2 tick。假设错。
- 假设“离线同步抹掉了跨帧依赖”：撤掉修复后图序确实错（Cascade3 排在 Deferred Light 之后，5 次运行稳定复现），但**相机瞬移 20 m/帧时修复前后仍逐位相同**。假设也不成立。

真因是**场景里没有东西在动**：

- csm_slow 是 2 cm/帧（0.6 m/s），36° FOV、80 m 距离下是亚像素位移，画面等于静止。
- 相机移动时，远级联读到的陈旧深度图与当前帧深度图**内容几乎一致**（都只含静止的地面和盒子），所以读上一帧和读本帧画面一样。
- 光源旋转同理：光源变了但投影物没动，远级联深度图里的遮挡关系不变。

### 正确基线：让投影物自己动

`caster_move.sequence.json` 让 Box_Cascade3 在 x 轴上 -6 与 -2 之间每帧跳变，相机与光源全静止。同一配置（4 级联 / 4096 / quality 2）下：

| 序列 | 动的对象 | 修复前 vs 修复后逐帧差异（px>8，frame 1..） |
|---|---|---|
| caster_move | 投影物 | 24843 25122 24843 25122 24843 25122 24843 |
| csm_teleport | 相机 | 0 0 0 0 0 0 0 |
| csm_bigstep | 相机 | 0 0 0 0 0 0 0 |
| csm_lightsnap | 光源 | 0 0 0 0 0 0 0 |

差异集中在屏幕上方那个盒子的阴影：未修复版阴影向左甩出去约一个盒宽，已修复版阴影贴着盒子。占屏 0.79%（24843/3145728）。

### 工具链（已落地，可执行）

- `./ya sequence HelloMaterial record --config <cfg>` 新增 `--config`，把 4 级联钉进录制本身，不再依赖机器上 Runtime.json 的状态。
- `Example/HelloMaterial/Content/Automation/shadow-4cascade.json` 是基线配置资产。
- `./ya shadow ab --a <坏> --b <好> --expect-signal` 判定补丁是否在画面上生效；`./ya shadow baselines` 列出基线表。
- 判定自带双向自检：差异 >0 直接采信；差异 =0 时先看录制内部帧间运动，静止录制一律 REFUSED，避免把“没动”误读成“没差异”。

### 仍然未证实 / 下一步

- 抖动（jitter，逐帧来回跳）本身仍未用工具判红：现有基线证明的是“远级联读陈旧数据”，表现为阴影位置错，不是抖动幅度。要判抖动需要同一序列下逐帧位置的连续性指标，`analyse` 的 edge track 已具备，待接。
- 阴影数学未提交候选（相机相对窗口、三轴吸附等）仍待画面确认后重评；3 条红 DirectionalShadowMathTest 与它们相关。

### 2026-11-26 更新：两个提交已落地，三类现象已分开归档

当前基线 `7ff3fea7f`：

- `f5b5ca62a` 修「阴影完全不可见」（bias 单位按 `texelWorld / depthRange` 换算）。
- `7ff3fea7f` 修 H4（同一张图两个 import 之间连边）—— 即本文档推断的「半屏闪烁」形态。

**这两笔都不含抖动修复**。相机相对固定窗口 + 三轴吸附那套改动留在 `refs/backup/pre-reorder`（`48f249449`），本基线树里没有（`grep windowMin|snappedX` = 0）。因此第三类「窗口伸缩导致爬行」仍然存在，正好可拿来做 A/B。

三类现象的根因、覆盖情况与判据限制已单独归档：见 [shadow-three-symptoms.md](shadow-three-symptoms.md)。本文档继续只负责「先造闭环」这条线的推进。

## 已证实：Light 在远级联写入之前执行（H4 的具体形态）

证据：./ya run HelloMaterial -- --scene <ShadowCascadeFarther> --exit-after-frame 8 --render-graph-trace --log-level info，日志 .agents/tmp/rgtrace/run.log，4 次 Deferred 图 dump 顺序完全一致：

GBuffer → Cascade0 → SSAO → Cascade1 → **Deferred Light** → Cascade2 → SSR → Cascade3 → …

- dependencies(18) 里没有任何 Cascade→Light 边。Light 读整组 import BasicShadowMap.Directional，级联写逐层 import DirectionalShadow.Depth.i，图按句柄追踪（RenderGraph.cpp:1177 textureAccesses 以 RGTextureHandle 为键），看不出是同一张图。
- 顺序由 Kahn FIFO（RenderGraph.cpp:1497）按“链长”决定：级联是长度 4 的链，Light 在第 3 波，所以恰好插在 Cascade1 和 Cascade2 之间。DeferredRenderPipeline.cpp:1719 的注释“Shadow pass must execute before light pass”没有任何机制保证。
- 后果：级联 2/3 读到的是上一帧的深度图，配本帧的阴影矩阵。层 2/3 仍处于上帧 finalize 的 ShaderReadOnly，所以连布局转换屏障都不会发，验证层也不报。
- 对应现象：只有远处（级联 2/3）抖；相机静止时两帧图一样所以不可见；抖幅正比于每帧相机位移（快摇更重）；屏幕上远级联那一半全错、近级联那一半对——“半屏闪烁”；2 层时 Cascade0/1 都在 Light 之前，所以不复现。
- 同型风险：BasicShadowMap.Point / BasicShadowMap.Spot 也是“写一个 import、读另一个 import”，顺序同样是巧合。

## 从代码推出的假说（待工具判定，未证实）

数字取 ShadowCascadeFarther + 4 层默认 splits {0.05,0.25,0.65}、distance 50、fov≈60° 的估算。

- H1 级联切换扫过影子（S1/S2）。级联按视空间平面深度选（LightPass.slang:217），平移和偏航都会改变同一世界点的深度。split≈{2.5,12.5,32.5,50}；Box_Cascade2 深度≈35.3，Box_Cascade3≈46.9，靠近 32.5 和 50。一个点跨过 split 时，texelWorld 从约 0.10 跳到 0.15（1024），PCF 核宽与世界 slack（2×texelWorld）同时跳变，边缘在世界里移动约一个纹素。解释为什么 2 层不复现：2 层的 split 不在箱子附近。
- ~~H2 多 View 共用阴影图~~：用户确认只有一个 editor viewport，排除。
- H4 写读用了同一张图的两个不同 import（单视口也成立，S3 首选）。级联 pass 写的是逐层 import "DirectionalShadow.Depth.{i}"（DirectionalShadowPass.cpp:193），光照 pass 读的是整组 import "BasicShadowMap.Directional"（BasicShadowMapTechnique.cpp:121，DeferredFrameGraphPasses.cpp:248/293），图里没有任何 pass 写后者。若渲染图按 import 句柄而不是 VkImage 追踪状态，级联写→光照读之间就没有依赖边和屏障；graph 管理的 pass 又跳过 beginRendering 自带的布局转换（VulkanCommandBuffer.cpp:1135）。后果：光照 pass 可能读到半写的或上一帧的阴影图，配本帧的阴影矩阵。只在画面随帧变化（相机运动）时可见，误差随速度增大，形态是成片撕裂——同时解释 S1/S2/S3。另有 MAX_FLIGHTS_IN_FLIGHT=2 而方向光阴影图只有一张，跨帧 WAR 也要一并查。
  判定（全部机械、不看画面）：① dump 编译后的拓扑，看每个 "Directional Shadow Cascade i" 到 Light 是否有依赖边、两者之间是否发出该 VkImage 的屏障；② syncval 跑 csm_shake，看是否报该图的 RAW/WAR；③ 对照实验：在级联写和光照读之间强制一次全屏障，抖动是否消失。
- H3 TAA 历史在运动下对高对比阴影边的拒绝/钳制（S2/S3 备选）。

## 感知工具升级：记录“为什么”，不只是“是什么”

模型不擅长看视频，所以把判断变成查表：

1. 探针每体素每帧在 lum 之外再记：shadow factor（光照前，排除 SSAO/IBL 污染）、primary/secondary cascade、blend、比较余量（curDepth − storedDepth − bias，以纹素计）、光空间纹素坐标的小数部分。
2. 分析器给每次 shadow factor 跳变归类：同帧 cascade 变了 → H1；cascade 不变但纹素小数部分变了 → 吸附失效；余量贴近 0 → bias/acne；以上全不变 → 同步/竞争或 TAA。
3. S3 用 Vulkan 同步校验（syncval）跑实时节奏录制：竞争会被文字报出，不靠看画面。

## 闭环四步

1. **生效配置进产物**：每次录制写出实际生效的 cascades、分辨率、splits、bias、filter、帧在途数、是否逐帧等 GPU。检查器读到层数 ≠ 期望就拒绝出结论，而不是给出绿。
2. **探针双向标定**：同一 sequence、同一配置（4 层），HEAD 必须判红，oldmain 必须判绿。判不出差异 = 探针无效，先修探针。
3. **确认复现路径**：如果离线确定性录制在 HEAD 上也判不红，说明缺陷在录制抹掉的东西里（帧在途、阴影 VP 与相机差一帧、per-frame UBO 被覆写），那就要加实时节奏录制模式，而不是继续改 fitCascade。
4. **修复只按判据验收**：任何改动（含移植 oldmain）在 4 层下跑同一判据，红转绿并且 2 层/1 层不回退才算数。

## 候选已知坏用例

- ShadowCascadeFarther 变体：光俯仰 -45°/偏航 0 时整帧 100% 纯黑（含地面），-30° 正常、-60° 偏暗（ambient-black 观察）。静态、确定性，疑似光空间基或深度窗退化，可作标定用的第一个红。

## 修复候选：oldmain 移植清单（只在判据标定后执行）

- P1+P2 同一笔：fitCascade 改为 oldmain buildCascadeViewProjection 形状；CachedLightBasis（key 含 dir+worldUp）；lightView[3][2]=0；near/far 取全体 caster 范围；LightAxisExtent→CasterDepthRange；buildCascades 收 cameraView。
- P3：RenderFrameExtractor measureCasterDepthRange 逐 AABB 投影。
- P4：CascadeData 返回 texelWorldSizes/depthRangeWorld，消费方只拷贝。
- P5：bias 契约 + deferred 接线（真 bug：DeferredRenderPipeline 从不设 directionalBiasTexels，恒为 2.0）。
- 常量：MIN_CASCADE_DEPTH_RANGE=1.0，CASTER_DEPTH_MARGIN=0.05。
- 可选延后：ShadowSlack（治 bias 重复，不治抖动）、ShadowCacheSignature（性能）、spot/point 采样统一。
- 3 个红测试是真红，修实现不改测试。
- 依据：oldmain-shadow-diff 报告（八维对照）。

## 不做

- 不改默认层数或预设来“验证”。
- 不在判据未标定前提交阴影改动。

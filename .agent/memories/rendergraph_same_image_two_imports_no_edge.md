---
title: 同一张图被 import 两次（逐层写 + 整组读）时渲染图没有依赖边：CSM 远级联读到上一帧
triggers: CSM 只有远处影子在相机运动时抖、快速摇镜半屏闪、2 层不复现 4 层复现；或某个 pass 读的 import 与写它的 pass 用的不是同一个 import 句柄；或注释说“A 必须在 B 之前”但没有 dependsOn/资源边时读这篇；含 --render-graph-trace 判定法与“离线录制会把它藏起来”的原因
domain: render
---

# 同图双 import 无依赖边：CSM 远级联抖动/半屏闪

## 现象

- 4 层 CSM、相机前后移动时远处影子原地抖；快速摇镜抖得更厉害，屏幕上一大片同时闪。
- 相机静止看不出来；2 层 CSM 不复现。
- 改阴影数学（吸附、深度窗口、bias 单位）怎么改都不消失——方向错了两天。

## 根因

- 级联 pass 写逐层 import `DirectionalShadow.Depth.i`（DirectionalShadowPass.cpp），Light 读整组 import `BasicShadowMap.Directional`（BasicShadowMapTechnique.cpp）。底层是同一张 VkImage。
- `RenderGraph::compile` 原先只按 `RGTextureHandle` 记读写者，两个句柄被当成两个资源：Light 与任何级联之间都没有边。
- 没有边时顺序由 Kahn FIFO 的“链长”决定：4 个级联是长度 4 的链，Light 被排在 Cascade1 与 Cascade2 之间。2 层时两个级联都在 Light 之前，所以不复现。
- 级联 2/3 读到上一帧的深度图配本帧矩阵；这两层还停在上帧 finalize 的 ShaderReadOnly，连布局屏障都不发，验证层不报。
- 同型：Point/Spot 阴影也是“写一个 import、读另一个 import”，顺序正确只是巧合。

## 修法（已落）

`RenderGraph::compile` 额外按“import 背后的 IImage + 子资源范围”记访问；不同句柄、范围重叠时补 RAW/WAR/WAW 边，范围不重叠（不同层）不加边。测试：RenderGraphCoreTest 的 `CompileOrdersLayerWritesBeforeAnArrayReadOfTheSameImage` / `CompileOrdersAWriteAfterAReadThroughAnotherImport` / `CompileKeepsDisjointLayersOfOneImageIndependent`，去掉修复时前两条红。

## 判定法（不看画面）

```
./ya run HelloMaterial -- --scene <abs>/ShadowCascadeFarther.scene.json --exit-after-frame 8 --no-focus --render-graph-trace --log-level info
```

看 `executor 'Deferred'` 的 `order(...)` 与 `dependencies(...)`：写者全部排在读者之前、且有边，才算对。注释里的“必须在前”不算证据。

## 为什么离线录制看不见

`./ya sequence record` 每录一帧位姿至少保持两个 tick（截图要跨 tick finalize），上一帧的阴影图与本帧位姿相同，读到旧图也是对的图。修复前后 80 帧 PNG 只有 1 帧不同、体素 flicker 数字几乎不变。凡是“读到上一帧”的缺陷，必须用每 tick 推进位姿的录制才能观测。

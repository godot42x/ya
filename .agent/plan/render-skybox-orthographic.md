# 天空盒与正交相机

状态：**已实现**。编辑器 Ortho XY 视图的背景从「中间一块 1 世界单位的天空 + 其余全黑」变成铺满
的天空，且与透视视图看起来一致。

## 业界共识：天空盒不参与场景投影

四个实现放一起看，结论一致：天空盒是全屏 pass，方向只由相机姿态（和参考 FOV）决定，不乘场景
投影。差别只在正交时怎么给方向。

| 引擎 | 顶点来源 | 方向来源 | 正交处理 |
| --- | --- | --- | --- |
| Filament | `vertexDomain: device` 全屏四边形 | 引擎按投影算出的 `eyeDirection` | 随投影，正交即平行 |
| Godot | 全屏三角形 `(-1,-3)(-1,1)(3,1)` | `(ndc + proj.xy) / proj.zw`，z 固定 −1 | 默认用很低的参考 FOV |
| Unity 内置 | 全屏 | 相机姿态 | 为正交单独投影，结果与相机尺寸无关 |
| three.js | 相机处 1 单位 Box、BackSide、`z=w` | 顶点位置 | 未处理，正交视锥大于 1 单位就露馅 |

关键引用：Unity Graphics PR #2955（已合并 2021-02，「the result is now independant of the camera
size」）、Godot issue #23077 与其修复 PR #120032、Filament `filament/src/materials/skybox.mat`、
three.js `WebGLBackground.js` + `backgroundCube.glsl.js`。Unreal 只有论坛报告（正交下天空盒不生效）。

## 落点

`Engine/Shader/Slang/Skybox.slang`：

1. 顶点直接写 clip space（`pos.xy * 2`，`z = w = 1`），天空覆盖与投影无关。
2. 片元按投影重建方向：`(ndc * tanHalf, -1)` 再乘相机旋转的转置。透视下与旧实现等价。
3. 正交用固定 60° 参考 FOV，不用视图的正交范围——后者会把整幅全景摊到视锥里（鱼眼）。

正交判定用 `proj[2][3]` 与 `proj[3][2]` 之一为 −1；**布局约定不确定，两个都要测**——只测一个时
透视帧被判成正交，天空会缩成 60° 参考（实测 42.47% 像素被改）。

## 证据

- 透视：与改动前逐像素只差 29/1168440（0.002%，峰值 1），即双线性边缘差异。
- 正交：背景铺满；与透视对照图见 `Engine/Saved/VisualRegression/2026-12-03/skybox-v5-ortho-vs-persp-*/`。
- 只改注释后重跑：`noise floor: identical`，说明顶点/片元改动是唯一变量。

## 未覆盖

GL 后端未单独构建设图（本机构建轴是 Vulkan）；GL 侧走同一份 Slang 的离线下译，`shader-source`、
`shader-headers` 两个门禁已绿。
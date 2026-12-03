# AssetClosure 结构级差异：定位到镜面 IBL 预过滤

2026-12-03。稳定基线上重测：Vulkan vs OpenGL，137584 像素、mean 0.226%、peak 51。

## 这个场景是什么

`AssetClosure` 有 8 个实体，其中 **4 个是 prefab 实例**（实体本身无组件，只有 `overrides` 指向 `Root` / `Root/Body`）：
`StaticA`、`StaticB`（gltf 静态网格）、`SkinnedA`、`SkinnedB`（`Skinned.gltf`，带 skin 与 `Animation/Wave`）。
另有 Skybox、Environment Lighting（irradiance + prefilter，源为场景天空盒）、Camera、Directional Light（intensity 2.5）。

画面上能看到的四个大三角（两个棋盘格、一个纯红、一个纯蓝）全部来自这 4 个 prefab 实例。

## 差异在哪

| 区域 | 差异像素 | peak |
| --- | --- | --- |
| 左棋盘格（x 417–920） | 81841 | 51 |
| 右两个实心三角（x 1199–1661） | 55743 | 29 |
| 天空、水面、山 | **0** | 0 |

差异全是**物体上的着色**，不是几何、不是遮挡、不是 prefab 装配：四个网格在两端位置与轮廓完全一致，
连 AA 边缘都在掩膜外（差异是整片填充色）。

## 定性（对照实验，只改一个变量）

复制场景、分别关掉环境光的两个子项，再跑两端：

| 变体 | 左棋盘 | 右三角 | 天空水面 |
| --- | --- | --- | --- |
| 原始 | 81841 px / peak 51 | 55743 px / peak 29 | 0 |
| 关 irradiance | 82970 px / peak 51 | 75513 px / peak 33 | 0 |
| **关 prefilter** | **0** | **0** | **0** |

**关掉 `bEnablePrefilter`（镜面 IBL 预过滤）后两端逐像素相同。** 关 irradiance 反而差异变大，
说明分歧不在漫反射环境光，而在**预过滤后的镜面反射**这一项。

这也解释了通道分布：差异恒以蓝色通道最大（天空偏蓝），且阴影里的物体差异更大（直接光被遮挡后，
间接项占比变高）。

## 结论

- prefab 参与了「这些网格从哪来」，但**不是差异来源**：装配、变换、材质绑定两端一致。
- 真正的分歧点是 `CubeMap2PBRPrefilteredEnv` / `EnvironmentLightingProcessor` 这条预过滤链：
  同一份源天空盒，两端预过滤出不同的结果。

## 下一步（按可能性）

1. **源 cubemap 的 mip 链**：预过滤用 `textureLod` 采样天空盒，而天空盒本身在 LOD0 两端一致——
   若 GL 侧 cubemap 没有 mip 或被 clamp 到 LOD0，预过滤结果必然不同。
2. **预过滤采样参数**：采样数、粗糙度→mip 映射、GGX 重要性采样常量是否有后端差异。
3. **预过滤输出的格式/编码**：预过滤图是 RGBA16F 还是 RGBA8、是否经 sRGB 编码，两端是否一致。

判据：直接对比两端预过滤输出的同一 mip/face（可临时把预过滤结果整屏画出来），比比对物体着色更直接。
# AssetClosure 结构级差异：根因是天空盒 mip 链的两种降采样

2026-12-03。稳定基线上 Vulkan vs OpenGL：137584 像素、mean 0.226%、peak 51。本文是完整定性，
每一步只改一个变量。

## 场景构成（prefab 参与，但不是差异来源）

8 个实体，其中 4 个是 prefab 实例（实体无组件，只有 `overrides` 指向 `Root` / `Root/Body`）：
`StaticA`/`StaticB`（gltf 静态网格）、`SkinnedA`/`SkinnedB`（带 skin 与 `Animation/Wave`）。
其余是 Skybox、Environment Lighting（irradiance + prefilter，源自场景天空盒）、Camera、Directional Light。

画面上的四个大三角全部来自这 4 个 prefab。两端**位置、轮廓、AA 边缘一致**，差异是整片填充色 →
装配、变换、材质绑定都不是问题。

## 定位一：差异在镜面 IBL，不在漫反射环境光

| 变体 | 左棋盘 | 右三角 | 天空水面 |
| --- | --- | --- | --- |
| 原始 | 81841 px / peak 51 | 55743 px / peak 29 | 0 |
| 关 irradiance | 82970 px / peak 51 | 75513 px / peak 33 | 0 |
| **关 prefilter** | **0** | **0** | **0** |

## 定位二：差异随粗糙度变化

把场景覆盖里的材质粗糙度分别设为 0 与 0.9：`roughness=0.9` 时右三角差异**归零**（peak 7），
`roughness=0` 仍是大差异。说明分歧在镜面反射的清晰端——也就是**预过滤 mip 的选择/内容**。
（左棋盘那 81841 三个变体一模一样，是因为它的材质来自 gltf，场景覆盖改不到。）

## 定位三：源 cubemap 的 mip 链是唯一变量

临时让天空盒 cubemap 只声明 1 级（预过滤因此只能采 LOD0），两端跑同一命令：

| 变体 | 左棋盘 | 右三角 | 全图 |
| --- | --- | --- | --- |
| 有 mip | 81841 / peak 51 | 55743 / peak 29 | 137584 |
| **无 mip** | **0 / peak 1** | **0 / peak 1** | **0** |

**两端逐像素相同。** 探针已移除，撤除后基线哈希与之前完全一致（`8c56ebb1a0`）。

## 机制

预过滤输出是硬编码的（`R16G16B16A16_SFLOAT` + 全 mip 链，`chooseEnvironmentPrefilterFormat` /
`computeEnvironmentPrefilterMipLevels`），两端一致；预过滤 shader 也是同一份。
唯一不同的是**源 cubemap 的 mip 内容**：

- Vulkan：`VulkanCommandSink::generateMipmaps` 逐级 `vkCmdBlitImage`，线性过滤；
- OpenGL：`GLCommandSink` 调 `glGenerateMipmap`，GL 规范**不规定**降采样过滤方式（实现通常是盒式）。

两种降采样给出不同的高层 mip，预过滤按粗糙度采样这些 mip，于是所有受 IBL 镜面影响的材质都不同色。
这也解释了通道分布（蓝色最大，因为天空偏蓝）与阴影区差异更大（间接项占比高）。

## 修法

**RHI 里只留一种 mip 生成实现**：GL 侧用逐级 `glBlitFramebuffer`（`GL_LINEAR`）代替 `glGenerateMipmap`，
与 Vulkan 的 blit 链同算法；或反过来让两端都走一个共享的 compute/全屏 pass。
`supportsMipGeneration` 仍然保留（能力查询），但**生成路径不再是两份**。

顺带的历史包袱：两条链的入口分别是 `VulkanCommandSink::generateMipmaps` 与 `GLCommandSink` 的
`glGenerateMipmap` 分支，能力位为真时由 `ImageResource` 自动选择——正是「同一语义两处实现」的典型。

## 验收

改完后重跑矩阵，`AssetClosure` 应从「结构级 137584 px」降到数值级；判据就是本文的三种对照：
原始 vs 关 prefilter（应仍为 0 差异的单变量对照）、roughness 扫描、有无 mip。
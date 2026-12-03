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
## 契约化改造（2026-12-03 同轮）

### 实现

- 新增 `RHI/Core/MipGeneration.h`：`EMipGenerationMode { Undefined = 0, LinearBlit, Box, Count }`，
  配 `mipGenerationModeName()` 与 `mipGenerationModeBit()`（一位一模式，0..Count-1 互不重叠）。
- `ICommandSink::generateMipmaps` 与 `CommandBuffer::generateMipmaps` 增加必填 `mode`，**无默认值**。
- Vulkan：`LinearBlit` 保留逐级 `vkCmdBlitImage(..., VK_FILTER_LINEAR)`；`Box`/`Undefined` 立即
  `YA_CORE_ASSERT` + 具名 `YA_CORE_ERROR`（含模式名、image label、format），返回 false。
- OpenGL：删除 `glGenerateMipmap`，改为逐级 `glBlitFramebuffer(..., GL_LINEAR)`，按 cube face /
  array layer 附加子资源（复用 `attachSubresource`）；`Box`/`Undefined` 同样具名拒绝。全仓
  `glGenerateMipmap` 出现次数为 0。
- 能力位：`RenderCapabilities::mipGenerationModes` 一位一模式；两端初始化都只声明 `LinearBlit`，
  并用参考格式回查一次，声明了却查不到就告警。新增 `IRender::supportsMipGeneration(format, mode)`
  （默认按能力位 + 旧 format 查询），使「格式 + 模式」可判定；两端加 `using` 避免隐藏重载。
- 上传路径：`TextureUploadService` 显式传 `LinearBlit`；
  `ImageResource::resolveTextureImageLayout` 只在 `supportsMipGeneration(format, LinearBlit)` 为真时
  请求生成，不再有第二份实现可回落。
- 测试：`TextureUploadServiceTest` 记录 `requestedMipMode` 并断言服务传的是 `LinearBlit`（非
  `Undefined`），保留 `requestedMipLayout`；所有 mock 与调用点改为 4 参数，无测试后门。

### 机制更正（本文原「机制」一节不成立）

原「机制」把差异归到 `generateMipmaps` 的两种降采样。给两端 `generateMipmaps` 加临时探针后跑
`AssetClosure`，**两端一次都没有进入该函数**——本场景根本没有走 GPU mip 生成。真正的差异链是
**预过滤 cubemap**，它按 mip 逐个 render pass 写入：

- `GLCommandSink::applyBeginRendering` 只把 view 的 `baseArrayLayer` 传进 `FrameBufferCreateInfo`，
  丢了 `baseMipLevel`；`GLFrameBuffer::attachImage` 又以 level 0 附加。于是 7 级预过滤全部写进
  level 0，1..6 保持未定义；PBR 按粗糙度 `SampleLevel` 这些 mip，镜面 IBL 全部不同色。
- Vulkan 用 image view 建 attachment，mip 由 view 携带，所以只有 GL 错。
- 修法：`FrameBufferCreateInfo` 增加 `colorMips` / `depthMip`，GL 按 view 的 `baseMipLevel` 附加，
  `GLFrameBufferCache` 的 key 一并加入 mip。

结论：契约改造本身是必要收口（去掉两份生成实现、把模式变成参数），但**这次 0 差异来自 GL 渲染
目标补齐 mip 层级**，不是 `generateMipmaps` 的替换。

### 验收（原样命令）

| 项 | 结果 |
| --- | --- |
| `./ya b ya-game-runtime ya-runtime` | exit 0 |
| AssetClosure `--frame 20` 两端 | px>8 **137584 → 0**，peak **51 → 1**，mean 0.226% → 0.0007% |
| Vulkan 基线哈希 | `8c56ebb1a0…` 未变（与 pre-change 一致） |
| 同端重跑两次 | Vulkan / GL 各自逐字节相同 |

10 场景 × 2 端矩阵（`--frame 20`，Vulkan vs OpenGL）：

| 场景 | identical | peak | px>8 | mean% |
| --- | --- | --- | --- | --- |
| AssetClosure | no | 1 | 0 | 0.0007 |
| HelloMaterial | no | 1 | 0 | 0.0000 |
| ShadowCascadeFarther | no | 186 | 2 | 0.0000 |
| ShadowCascadeHigh | no | 186 | 1 | 0.0000 |
| ShadowCascadeProbe | no | 1 | 0 | 0.0000 |
| ShadowCascadeProbeFar | no | 1 | 0 | 0.0000 |
| ShadowCornerProbe | yes | 0 | 0 | 0.0000 |
| ShadowSnap | no | 1 | 0 | 0.0000 |
| SurfaceSidedness | yes | 0 | 0 | 0.0000 |
| SurfaceState | yes | 0 | 0 | 0.0000 |

`ShadowCornerProbe` / `SurfaceSidedness` / `SurfaceState` 仍是逐像素 identical；
`ShadowCascadeFarther` / `ShadowCascadeHigh` 保留原有的单像素离群（2 / 1 px），不是本次引入。

| 门禁 | 结果 |
| --- | --- |
| `./ya test --target ya --filter '*Mip*'` | 4 PASSED |
| `./ya test --target ya --filter '*CommandBuffer*'` | 9 PASSED |
| `./ya test --target ya --filter '*TextureUpload*'` | 5 PASSED |
| `./ya lint --only export-contract` | PASS（只更新 rhi-gl / rhi-vulkan 两张表） |
| `./ya lint --only docs-index` | PASS |

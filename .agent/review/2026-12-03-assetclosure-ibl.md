# AssetClosure 结构级差异：GL 把每一级 mip 都写进了 level 0

2026-12-03。稳定基线上 Vulkan vs OpenGL：137584 像素、mean 0.226%、peak 51。现在 `px>8 = 0`、`peak = 1`。
本文按最终结论重写，末尾附一次被推翻的定性记录。

## 场景构成（prefab 参与，但不是差异来源）

8 个实体，其中 4 个是 prefab 实例（实体无组件，只有 `overrides` 指向 `Root` / `Root/Body`）：
`StaticA`/`StaticB`（gltf 静态网格）、`SkinnedA`/`SkinnedB`（带 skin 与 `Animation/Wave`）。
其余是 Skybox、Environment Lighting（irradiance + prefilter，源自场景天空盒）、Camera、Directional Light。

四个大三角全部来自这 4 个 prefab；两端位置、轮廓、AA 边缘一致，差异是整片填充色 → 装配/变换/材质绑定都不是问题。

## 定位过程（每步只改一个变量）

| 对照 | 结果 | 推出了什么 |
| --- | --- | --- |
| 关 `bEnablePrefilter` | 两端 0 差异 | 分歧在镜面 IBL 预过滤 |
| 关 `bEnableIrradiance` | 差异更大 | 与漫反射环境光无关 |
| `roughness = 0.9` | 右三角差异归零（peak 7） | 分歧在镜面反射的清晰端 → mip |
| 让源 cubemap 只声明 1 级 mip | 两端 0 差异、peak 1 | 差异出现在「多级 mip」这条路上 |

## 真因

预过滤 cubemap 按 mip 逐个 render pass 写入（7 级）。GL 侧：

- `GLCommandSink::applyBeginRendering` 只把 view 的 `baseArrayLayer` 传进 `FrameBufferCreateInfo`，**丢了 `baseMipLevel`**；
- `GLFrameBuffer::attachImage` 固定以 level 0 附加。

于是 7 级预过滤全部写进 level 0，1..6 保持未定义；PBR 按粗糙度 `SampleLevel` 这些 mip，镜面 IBL 全部不同色。
Vulkan 用 image view 建 attachment，mip 由 view 携带，所以只有 GL 错。

为什么「只留 1 级 mip」的探针能让差异消失：那时两端都只有 level 0 可写，GL 的错误行为退化成正确行为。
这解释了观测、但**没有指向正确的机制**——见文末。

## 修法

`FrameBufferCreateInfo` 增加 `colorMips` / `depthMip`；GL 按 view 的 `baseMipLevel` 附加子资源；
`GLFrameBufferCache` 的 key 一并加入 mip，避免不同 mip 的 pass 复用同一个缓存 FBO。

## 契约化改造（同轮，独立于上面的修法）

起因是「同一语义两处实现」：`supportsMipGeneration` 只回答能不能生成，怎么生成各写各的。

- 新增 `RHI/Core/MipGeneration.h`：`EMipGenerationMode { Undefined = 0, LinearBlit, Box, Count }`，
  配 `mipGenerationModeName()` 与 `mipGenerationModeBit()`（一位一模式）。
- `ICommandSink::generateMipmaps` 与 `CommandBuffer::generateMipmaps` 增加必填 `mode`，**无默认值**——漏传编译不过。
- Vulkan：`LinearBlit` 保留逐级 `vkCmdBlitImage(..., VK_FILTER_LINEAR)`；`Box`/`Undefined` 立即
  `YA_CORE_ASSERT` + 具名 `YA_CORE_ERROR`（模式名 + image label + format），返回 false。
- OpenGL：删除 `glGenerateMipmap`，改逐级 `glBlitFramebuffer(..., GL_LINEAR)`，按 cube face / array layer 附加；
  `Box`/`Undefined` 同样具名拒绝。Engine 源码与测试里 `glGenerateMipmap` 出现 0 次。
- 能力位：`RenderCapabilities::mipGenerationModes` 一位一模式；两端初始化只声明 `LinearBlit`，并用参考格式回查，
  声明了却查不到就告警。新增 `IRender::supportsMipGeneration(format, mode)`，使「格式 + 模式」可判定。
- 上传：`TextureUploadService` 显式传 `LinearBlit`；`ImageResource` 自动路径只在
  `supportsMipGeneration(format, LinearBlit)` 为真时生成。
- 测试：`TextureUploadServiceTest` 记录 `requestedMipMode` 并断言服务传的是 `LinearBlit`（非 `Undefined`），
  保留 `requestedMipLayout`；mock 与调用点改 4 参数，无测试后门。

注意：AssetClosure 这条路径**不走** `generateMipmaps`（它的 mip 来自逐 mip render pass），
所以契约改造不是这 137584 像素的修复；它修的是另一类问题（生成方式不可指定、两端默认不同）。

## 验收

| 项 | 结果 |
| --- | --- |
| `./ya b ya-game-runtime ya-runtime` | exit 0 |
| AssetClosure 两端 | px>8 **137584 → 0**、peak **51 → 1**、mean 0.226% → **0.0007%** |
| Vulkan 哈希（改前 `8c56ebb1a0`） | **未变**，只动了 GL 侧 |
| 同端重跑两次 | Vulkan / GL 各自逐字节相同 |
| `*Mip*` / `*CommandBuffer*` / `*TextureUpload*` | 4 / 9 / 5 PASSED |
| `export-contract` / `docs-index` | PASS |

10 场景 × 2 端矩阵（`--frame 20`）：3 identical（ShadowCornerProbe / SurfaceSidedness / SurfaceState）、
6 个 numeric（peak ≤ 1、px>8 = 0，`AssetClosure` 与 `HelloMaterial` 在其中）、
2 个单像素离群仍是既有项（ShadowCascadeHigh / Farther，peak 186 但 1–2 px），本次未引入。

## 被推翻的定性（保留记录）

第一版把根因写成「`generateMipmaps` 两端降采样不同（Vulkan blit 线性 vs GL glGenerateMipmap 盒式）」。
证据链看起来成立：关 prefilter 后 0 差异、无 mip 后 0 差异。
推翻它的是给两端 `generateMipmaps` 加临时探针——**AssetClosure 一次都没进过该函数**。

三条观察都仍然为真，错的是把它们串起来的那一环：无 mip 探针之所以让差异消失，是因为它同时消除了
「多级 mip」这个前提，而不是因为它动到了生成函数。

教训：探针只能证明「这个变量影响结果」，不能证明「被测的那条路径被执行了」。
归因前必须确认代码真的走到了那一段——这次漏掉的就是这一步。
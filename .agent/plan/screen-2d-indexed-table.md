# 屏幕 2D 的采样契约收口（626）

状态：**已实现（2026-12-11）**。台账行 `626 [shader] 屏幕页程序并入索引表，白页回到普通 2D`；下面的「为什么今天不能直接照搬」记录的是移植前的现状，落地形状见文末。

## 参考实现做了什么

它把屏幕 2D 的三份采样契约收成两份：`YA_SCREEN_SAMPLER_ARRAY==2` 时走与场景 sprite 相同的索引表，其余走普通 2D；
同时删掉页程序，白页改回 1x1 普通 2D，屏幕批次拿到非 2D 纹理时具名拒绝。

## 为什么今天不能直接照搬

参考实现之所以只有 6 个文件，是因为它依赖的索引表基础设施在那边**已经存在**。今天 main 上：

- `Engine/Shader/indexed_texture_gen.py` 不存在（`Engine/Shader/__pycache__/` 里只剩一个旧 `.pyc`，说明生成器曾被删或从未迁入）；
- `Engine/Shader/Slang/Common/IndexedTextureSampling.slang`、`IndexedTextureProfiles.slang` 不存在；
- 世界与屏幕两条 2D 都还是朴素的 `[[vk::binding(0,1)]] Sampler2D uTextures[N]`（`Sprite2DWorld.slang:26`、`Sprite2DScreen.slang:34`）。

所以 626 = 搬基础设施 + 切两条路径，影响 2D/GUI 全部绘制，属于要单独排期的一笔，不该顺手做。

## 结论：局部调整（重写机制的落点，沿用它的契约思想）

不复活第一代的「纹理数组页」设计，也不停在今天朴素的 `uTextures[i]`。要的是**一份采样契约、两种编码、按能力位选**：

- 契约：`sampleIndexedTexture(Sampler2D textures[CAP], uint index, uv, dx, dy)`，容量 `CAP` 是程序布局常量；
- 编码 A（frontier）：设备支持非均匀索引时 `textures[NonUniformResourceIndex(index)]`；
- 编码 B（comparable）：生成常量索引 switch，`CAP` 取设备上限允许的最大档；
- 档位与容量是**一个事实**（profile 表），由管线构建期按 `RenderCapabilities` + 反射出的其余占用选一次，
  不允许在绘制期切换（旧实现的 `indexed_texture::Capabilities::select()` 就是这个思路，可沿用）。

原因（约束归属）：动态索引采样器数组的限制只在 GLES 3.0 / WebGL2 成立，桌面 GL 4.1 与 Vulkan 都能直接索引；
而「一个批次一个 set、混装不同纹理」是我们自己的批次模型逼出来的。把这两件事混在一起，就是第一代「页」的由来：
它用数组纹理切片解决索引，代价是强制同 extent/同格式，于是需要白页哨兵与格式分组。

### 与既有档位模型的关系（2026-12-03 补充）

`plan/opengl-backend/plan.md` 已经有 Tier × Technique 模型：Tier 是具名 capability 组合（frontier / compatible），
**烘焙期选择**，共享层不出现 tier 宏。索引采样的 profile 正是这个模型的一个轴，不该另立一份事实；
今天真正缺的只有两件：tier → capability 的权威组合表，以及「谁在构建期选档」的入口（`--render-api` 只选后端，不选档）。
这两件与采样 profile 一起落，工作量是一张表加一个入口。

### 落地约束（与旧实现最大的不同）

旧实现的 profile 是**运行时 shader define**。今天的 GL shader 由 `ya-shader-glslgen` 离线生成（CompilerGLSL），
离线烘焙无法兑现「运行时 define 只挪数字」，所以对 GL 侧 profile 必须是**生成期轴**（按档位生成变体），
Vulkan 侧才可以继续用运行期 define。这一条决定生成器要先产出变体，而不是先产出可切换的宏。

### 落点

| 层 | 落点 |
| --- | --- |
| 事实 | `RenderCapabilities` 增 `nonUniformIndex`（现成的能力位聚合点，与 `baseVertexDraw` 同类） |
| 生成 | `Engine/Shader/` 下新增生成器 + profile 表，产出 Slang include 与 C++ 头（与 `slang_gen_header.py` 同一类工具） |
| 采样 | `Sprite2DWorld.slang`、`Sprite2DScreen.slang` 的 `uTextures[slot]` 换成契约调用 |
| 容量 | 今天的 `TEXTURE_SET_SIZE` define 已经是钩子（`ScreenDraw.cpp` 构造程序时传入），改为由 profile 决定 |
| 拒答 | 屏幕批次拿到非 2D 纹理、或索引超容量时具名拒绝（不要白页兜底） |

### 双端一致性怎么保证

「GL 与 Vulkan 出图对比」会混入别的差异，判据要更窄：**在同一后端上强制两种编码**（Vulkan 上强制走常量 switch、
GL 上强制走非均匀索引），两次出图逐像素相同；再叠一条同场景同管道的双端对比。前者证明编码等价，后者证明后端没别的漂移。

### 顺序

1. 生成器 + profile + 契约 include，**不动调用方**，用一次双后端出图证明零变化；
2. 世界 sprite 切到契约（先世界：它的索引来自顶点，语义最直）；
3. 屏幕/GUI 切到契约，容量由 profile 决定，非 2D 纹理具名拒绝。
## 落地（2026-12-11）

移植的是契约，不是旧实现里的页设计。main 从来没有页程序与白页，所以「删页程序、白页回普通 2D」
在这里是空集；真正缺的是索引采样的两份编码与选档入口。

| 层 | 落点 |
| --- | --- |
| 事实 | `indexed_texture::Capabilities` 并入 `RenderCapabilities::indexedTextures`；Vulkan 从 `shaderSampledImageArrayNonUniformIndexing` 与设备 limits 填，GL 从 `GL_MAX_TEXTURE_IMAGE_UNITS` / `GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS` 填且不声称非均匀索引 |
| 生成 | `Engine/Shader/indexed_texture_gen.py` + `IndexedTextureProfiles.json`：四档（Native64 / Native16 / Literal16 / Literal1），同源产出 `Slang/Common/IndexedTextureProfiles.slang`、`IndexedTextureSampling.slang` 与 C++ 表；`slang_gen_header.py` 把 `@gen-skip` 当作成功而不是编译失败 |
| 选档 | `indexed_texture::selectTableLayout` 按「非均匀索引是否启用 + 其他描述符预算」选一次；`ScreenDrawPipelines`、`Sprite2DStage`、`ViewOverlayStage` 在 init 选档，descriptor set 的 `descriptorCount`、shader 的 `YA_INDEXED_TEXTURE_PROFILE`、批计划的容量读同一个 layout |
| 采样 | `Sprite2DWorld.slang`、`Sprite2DScreen.slang`、`Misc/BillboardWorld.slang` 的 `uTextures[i]` 改为 `sampleIndexedTexture(...)`；梯度在分支/丢弃前算好 |
| 拒答 | 屏幕批次遇到非 2D 单层纹理时按 label 具名报错并拒绝该帧，不再绑一个维度不对的 view（页哨兵时代的白页兜底） |

GL 的「离线烘焙 vs 运行时 define」旧前提在 main 已不成立：两端都在运行时编译 Slang，
define 进入模块身份与缓存键，因此 profile 不需要生成期变体。

验收（2026-12-11）：

- Vulkan 选 `Native16`（本机 `maxPerStageDescriptorSamplers=16`），GL 选 `Literal16`；
  启动行分别打印 `profile=Native16` / `profile=Literal16`。
- 同一 Vulkan 后端用 `YA_VULKAN_NO_NON_UNIFORM=1` 强制 literal 编码，UI 区域逐像素相同；
  全图最大差 4/255（跨进程噪声量级）。
- 跨后端同一场景的 UI 区域 `mae=0 max=0`。
- `ya-render-2d-test` 39/39；全量 `ya test --target ya` 2443 例，2440 过，3 个既有 skip。
- `./ya lint --only indexed-texture-cache` PASS（生成器与产物同源，手改产物会红）。

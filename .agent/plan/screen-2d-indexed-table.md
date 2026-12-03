# 屏幕 2D 的采样契约收口（626）

状态：**待实现**，且比台账标题大。台账行 `626 [shader] 屏幕页程序并入索引表，白页回到普通 2D`。

## 参考实现做了什么

它把屏幕 2D 的三份采样契约收成两份：`YA_SCREEN_SAMPLER_ARRAY==2` 时走与场景 sprite 相同的索引表，其余走普通 2D；
同时删掉页程序，白页改回 1x1 普通 2D，屏幕批次拿到非 2D 纹理时具名拒绝。

## 为什么今天不能直接照搬

参考实现之所以只有 6 个文件，是因为它依赖的索引表基础设施在那边**已经存在**。今天 main 上：

- `Engine/Shader/indexed_texture_gen.py` 不存在（`Engine/Shader/__pycache__/` 里只剩一个旧 `.pyc`，说明生成器曾被删或从未迁入）；
- `Engine/Shader/Slang/Common/IndexedTextureSampling.slang`、`IndexedTextureProfiles.slang` 不存在；
- 世界与屏幕两条 2D 都还是朴素的 `[[vk::binding(0,1)]] Sampler2D uTextures[N]`（`Sprite2DWorld.slang:26`、`Sprite2DScreen.slang:34`）。

所以 626 = 搬基础设施 + 切两条路径，影响 2D/GUI 全部绘制，属于要单独排期的一笔，不该顺手做。

## 拆法（建议顺序）

1. 生成器 + 两个 Slang include 先落地，保持现有行为不变（新增文件，不动调用方），用一次双后端出图证明「零变化」。
2. 世界 sprite 切到索引表（与参考实现的顺序一致：先世界后屏幕）。
3. 屏幕批次切到索引表，并让非 2D 纹理具名拒绝；白页已经只对显式白槽生效（今天 `kScreenDrawWhiteCatalog` 就是这样），不需要再改。

## 与待办 `54bcfffa`（ScreenDraw 页表解析）的关系

今天核查结论：那条待办里说的**缺陷已经不存在**——`ScreenDraw.cpp` 写入侧只对 `kScreenDrawWhiteCatalog` 用白页，其余从真实纹理解析 sampler
（`resolveSamplerForTexture`），全目录也没有 `const_cast`。剩下的只是「把规划期 identity 与写入期 view+sampler 拆成两个类型」这一层重构，
目前没有观察到它对应的缺陷，所以**不单独做**；等第 2、3 步真的把表接进世界与屏幕时，这个拆分自然成为前提，再一起做。

## 验收

- 第一步：双后端同一场景出图与改动前逐像素相同（证明只是新增基础设施）。
- 第二、三步：世界/屏幕各选一个能独占画面的场景，两端各一张图；GL 必须真跑到（它的 sample 索引受限，正是这条能力存在的理由）。
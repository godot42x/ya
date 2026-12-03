# 材质池设计评估（对着当前渲染管线的材质排布）

2026-12-03。台账 800（`[render] a refused material pool is decided in prepare, and execute obeys`）
开工前先评估：这个设计今天合理吗，和管线的材质排布对不对得上。本文只给判断与方案，不含实现。

## 一、现状事实（都在当前树里可查）

| 维度 | 今天的样子 | 位置 |
| --- | --- | --- |
| 材质身份 | 每个材质实例一个全局稠密索引 `_instanceIndex`，创建时由工厂写入 | `Render3D/Material/Material.h:106,129`、`MaterialFactory.h:167` |
| 池子粒度 | 按「阶段 × 材质族」各一个池：forward 三个（pbr/phong/unlit）、deferred 三个 | `Common/ForwardLitPasses.h:134,161`、`Common/ForwardUnlitPass.h:94`、`Deferred/GBufferStage.h:78-80` |
| 每个材质的存储 | 一份 param UBO + param DS + resource DS + 两个版本号 | `MaterialDescPool.h:36-41` |
| 容量策略 | 2 倍增长、上限 `MAX_CAP = 2048`、只增不减 | `MaterialDescPool.h:28,58-73` |
| 扩容时机 | **已经在 prepare 里**（不是执行中途） | `ForwardLitPasses.cpp:459,481`、`GBufferStage.cpp:428,472,517` |
| 扩容后果 | 重建池与全部 DS/UBO，`force=true`，所有材质重传 | `MaterialDescPool.h:86-102` |
| 绑定粒度 | 每个 draw 绑一次 `resourceDS(materialIndex)`，没有按材质排序/合批 | `GBufferStage.cpp:605-694` |

## 二、判断

**基本选择合理**：按 (阶段 × 族) 分池、每材质一个 param UBO + 两张 DS、版本号驱动脏上传——
没有动态句柄、没有每帧重建、也没有 push descriptor 的依赖，简单且两个后端都好实现。

**但有三处不合理**：

1. **拒绝语义缺失（就是台账 800 指的那半截）**。`ensureCapacity` 溢出时 `assert` 后 `return false`
   （`MaterialDescPool.h:67-69`），调用方只把 false 当成「要不要 force 重传」
   （`ForwardLitPasses.cpp:459`、`GBufferStage.cpp:428`），**不中止**；紧接着仍按 `mat->getIndex()`
   去索引 `_paramUBOs` / `_resourceDSs`（`MaterialDescPool.h:88-101`）——容量没长上去，索引照样往里写。
   也就是说：决策在 prepare 已经做了，**execute 没有服从它**，失败退化成越界访问而不是具名拒绝。
2. **容量按「全局索引最大值」定，而不是按本 pass 实际画的材质**。索引是全局稠密的，
   池子却按消费者各开一份：每个消费者都为「全场景材质的并集」付 UBO 与 DS，包括它一场都不画的那些。
   一个游离的高位索引就会把某个池子从 16 直接翻到 2048。
3. **索引不回收、不紧凑，池子只增不减**。空闲/销毁的材质留下空洞，池子永远按高水位持有资源。

## 三、和「管线里材质排布」的匹配度

- 今天**没有按材质合批**：排序键里没有材质，draw 顺序由视图/网格类别桶决定，绑定是每 draw 一次。
  所以「一键一槽位」目前只买到「绑定时 O(1) 取句柄」，没有买到 draw call 上的任何收益。
- 同一材质在 forward 与 deferred 各有一份 param UBO 与各自的版本计数：改一次参数要两处上传，
  param 布局变化要改多个消费者。这是「材质身份（全局）」与「消费者存储（每阶段）」两个轴被压在一起的结果。
- 一旦将来要**按材质合批**（减少 bind、提高 draw 合并率），全局索引直接当槽位就成了阻碍：
  合批需要的是「本帧本 pass 的材质集合 → 紧凑槽位」，而今天的映射是全局稠密的。

## 四、方案（按成本递增，逐层可独立验收）

| 步骤 | 做什么 | 为什么先做它 |
| --- | --- | --- |
| **A（对应 800）** | `ensureCapacity` 的结论变成 prepare 的显式结果（拒绝 + 原因）；execute 看到拒绝就不绑、不画那批，整帧报出具名拒绝 | 现在失败是 UB，不是拒绝；这一层不修，后面所有容量策略都在沙上 |
| B | 容量按本帧实际材质数取 `next_pow2`，`MAX_CAP` 变成能力位/配置而不是魔法常量 | 去掉「一个游离索引翻倍整池」的放大效应 |
| C（和合批一起） | prepare 里建「本帧材质集合 → 紧凑槽位」的 frame-local 表，池子按紧凑集合定容，draw item 带槽位而非全局索引 | 让池子大小与实际绘制量挂钩，也为按材质合批铺路 |
| D（远期） | 一张全局材质表（UBO 数组 + 资源表），消费者只引用偏移 | 去掉 per-consumer 复制，参数只上传一次 |

A 与 B 是纯收口，不动数据流；C 改的是「索引的含义」，要和第 3 批的 tier→capability 表一起设计，
否则会出第二个「谁拥有槽位」的真相。

## 五、A 的验收判据

1. 构造超过 `MAX_CAP` 的材质集合（测试用假材质即可，不需要真设备），prepare 必须返回**具名拒绝**；
2. 同一场景 execute 阶段不得出现越界索引（断言/ASan 干净），且日志里能读到拒绝原因与数量；
3. 正常规模场景（几十个材质）行为与今天逐像素一致——这条用现有场景截图哈希判，不需要新的判据。
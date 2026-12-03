# 第 3 批：档位 profile 表与索引采样（方案，待批）

2026-12-03。这一批把台账 `626`（索引采样=一份契约+两种编码）与「能力位」合并，
因为两者要在同一张表、同一个入口上落地；分开做会造第二个真相。

## 目标

1. 存在一张**数据表**：一档一行，决定这一档跑哪些 pass、用哪些变体、什么格式/分辨率、
   索引编码与容量。新增档位只加一行（`RENDER-EXT-02`）。
2. 选档发生在**构建期**（一个入口），运行期只读编译期常量，不按能力分支（`RENDER-DEP-01`）。
3. 索引采样变成表里的一个轴：一份契约 + 两种编码，选档在生成期定（`626`）。

## 现状（当前树）

- 三条相关条款**已批准**：`RENDER-RESP-01`（档位只在上层选择，RHI/共享层契约不分叉）、
  `RENDER-DEP-01`（共享层不出现 `#if` 平台/档位宏，也不出现按后端/档位分支的运行时 `if`）、
  `RENDER-EXT-02`（新档位=加一行 profile）、`RENDER-EXT-03`（采样原语是档位变体）。
- 但**表本身还不存在**：`Engine/Source/Framework/Render` 里没有任何 profile 符号。
- 索引采样今天由**运行时**能力位决定：`screenBatchIndexBase()` 返回
  `{.vertexBase, .bRebaseIndices = !bDeviceBaseVertexDraw}`（`Render2D/TextureTableBatch.h:303,318`）。
  这正是 `RENDER-DEP-01` 要收掉的那种分支。
- `RenderCapabilities`（`RHI/Render.h:51`）是设备事实，不是档位；它该被**构造期**读一次，
  而不是在绘制路径上反复问。

## 方案

### 1. 表：`RenderProfile`（新增，唯一真源）

一档一行，字段只放「上层能决定的东西」：pass 集合、变体选择、格式/分辨率、
索引编码（`Uniform16` / `Uniform32` / `RebaseOffset`）、批容量上限。
**不得**出现资源 layout、描述符数量/绑定索引、pass 签名（`RENDER-RESP-01`）。

### 2. 入口：构建期选档

`./ya cfg --render-tier=<frontier|compatible>`（或等价 xmake option）选定一行，
生成一个 profile 头（走生成链，不手写），C++ 侧只 `#include` 生成结果。
运行期拿到的是常量，没有 `if (caps.x)` 的第二条路径。

### 3. 索引采样：一份契约 + 两种编码

- 契约：`ScreenBatchIndexBase` 的语义不变（顶点基址 + 是否重写索引），但**谁用哪种编码由表定**，
  由编译期常量表达；`bDeviceBaseVertexDraw` 只在档位选定时被校验一次（选了需要它的编码而设备不支持 →
  选档期报错，不是绘制时退化）。
- 两种编码：非均匀索引（rebase 写进索引）与均一索引（直接用 base vertex）；共享批处理代码两条都走，
  差别只在常量。

### 4. 第一步范围（本次只做这一层）

只加：表结构 + 生成器 + 生成头 + 契约 include + 选档入口；**不动任何绘制实现**。
这样它能独立验收（表能生成、选档能把常量传下去、现有画面逐像素不变）。

## 验收判据

1. 选 `frontier` 与 `compatible` 各构建一次，生成头不同、`kIndexEncoding` 不同；
2. 两种档位下现有场景截图与今天**逐像素一致**（第一步不含行为改动）；
3. 共享层 grep 不出新的按能力分支（`RENDER-DEP-01` 的验证方法）；
4. 选档期校验：为某档选一个设备不支持的编码时，构建期/启动期报具名错误，而不是绘制时静默退化。

## 不做的事

- 不新建第二个 WebGL2 档位（wasm 环境另有 gate）。
- 不在既有共享 pass 里原地加档位分支。
- 不动 RHI 契约与资源形态。

## 待批

1. 表的字段集合（上面第 1 节）是否够用、是否有该进表而现在没列的东西；
2. 选档入口用 `./ya cfg --render-tier=` 还是 xmake option；
3. `compatible` 档的索引编码是否先只声明 `RebaseOffset`（GL 侧生成期轴已具备，但采样原语的
   兼容变体还没落地，见 `RENDER-EXT-03` 的偏差）。
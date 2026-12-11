# 编译速度优化：逐项 A/B 实测（2026-11-29）

> 平台：darwin/arm64（Apple M5）；`${workspace_root}` 指主检出根，`${workspace_root}-wt-perf` 指并行的 perf 检出。

对象：`${workspace_root}-wt-perf`（分支 `recovery/build-speed-lab`，从 main `be6a67d59` 开出）
配置：mode=debug、unity on（batchsize 6）、xmake 对象缓存 on、ya_linkage=shared、ya_profile=engine
调研报告：`.agents/review/build-speed-2026-11-29.md`（本文只做实测，不重复它的估算）

**一句话：六项没有一项值得落地。** 有实测正收益的只有 PCH 的单 TU −14%，但被"每个模块一个 PCH"的 4.1 s 生成成本吃光；
batchsize 6→3 让前端 CPU 涨 73%；删一条 Core include 对扇出没有任何影响；`KeyCode` 那种内联体全量只值 41 ms；
测试在日常构建里本来就不存在；10 GiB 缓存已经装得下 debug+release 两代。
真正的差别不在这些选项上，而在**并行度被内存压到 1–2 个 job**（第 5.2 节，有日志原话）。

---

## 1. 口径（先读这一节，否则数字会被误读）

### 1.1 为什么不给"全量冷构建"的绝对秒数

本机 16 GB 内存、swap 常年 6–7/8 GiB 占用、且同时有另一条线的构建在跑（load 2–5）。
多线程构建的 wall 在同样内容下能从 480s 摆到 525s（8.4%），再叠加别的线就更大。
单线程全量冷构建一次要 1–2 小时，成本远大于它能给出的信息，已按组长要求放弃。

本文的判据分成三层，每层都有噪声基底：

| 判据 | 怎么测 | 噪声（实测） | 用途 |
|---|---|---|---|
| **固定 30 TU 前端 CPU** | 30 个最慢 TU，串行 `-fsyntax-only`，取 rusage 的 user+sys | 同一批内 ±2.7%（75.0/79.2/76.2 s；另一批 70.9/69.3 s） | 前后对比的主判据（只在同一批内比较） |
| **真构建 wall + 重编 TU 数** | `YA_BUILD_JOBS=1 YA_BUILD_MAX_JOBS=1 ./ya b …`，wall 和日志里的 `compiling` 行 | t_header 364.0 / 359.1 s（±0.7%） | "改一个头/一个 .cpp 要多久"的用户可见成本 |
| **单头解析代价** | `clang -ftime-trace` 的 `Source` 事件（含子头，inclusive） | 同 TU 重复 3 次 ±3% | 判断"搬走一个头里的一段到底值多少" |

**跨批漂移比批内噪声大得多**：同一个 30 TU 基准，14:25 那批是 76.8 s，14:57 那批是 70.1 s（−9%），中间什么都没改。
所以本文所有前后对比都是**同批交替**测的（A/B/A/B），不同批次的数字只作量级参考；这也是我把 C 项先误判成"−8.5%"、交替测后改判为"无变化"的原因。

单线程证据（每次构建都成立，取自本次日志）：

```
[ya_build] service.py:154 jobs=1 (YA_BUILD_JOBS, no sensing) --linkjobs=1, 2 machine slot(s)
[ya] launch.py:64 .../ya_lock.py --kind machine run -- xmake -P ${workspace_root}-wt-perf -j1 --linkjobs=1 ya-game-editor
```

### 1.2 一个必须先知道的事实：xmake 的对象缓存按"预处理后的内容"命中

`~/.local/share/xmake/modules/private/cache/build_cache.lua` 的 `cachekey()` = 编译器 + flags（**去掉 -D**）+ `hash.xxhash128(cppfile)`，而 `cppfile` 是预处理后的文件。
后果（实测）：往头里**只加注释**，113 个 TU 全部命中缓存，构建 16.2s；加一行**真正的 token**（`struct X{};`），同样 113 个 TU 全部真重编，构建 361s（单线程）。
所以"改一点东西重编大部分"只在语义改动时成立；纯排版/注释改动在今天其实几乎是免费的。本报告所有前后对比都用**会改变 token 的改动**。

### 1.3 两种批次分开写

- **污染批次**（14:29 之前，-j2，load 1.7–5，另一个项目在构建）：只能作比例参考，绝对值作废。
- **单线程批次**（14:29 之后，-j1，其余不变）：本文结论只用这一批。

---

## 2. 污染批次（仅比例，绝对值不可作结论）

| 项 | 值 1 | 值 2 | 说明 |
|---|---:|---:|---|
| 全量构建 `ya-testing + ya-game-editor`（381 TU） | 525.1 s | 480.8 s | 清空 `build/`（含对象缓存），-j2 |
| 紧随其后的空构建 | 6.0 s | 6.0 s | 调度/服务开销基线 |
| 改一个普通 .cpp（注释） | 7.7 s | 5.0 s | **缓存命中**，只重链 |
| 改一个普通 .cpp（加 token） | 6.7 s | — | 1 个 unity TU（6 源）+ 链接 |
| 改 `Core/Base.h`（注释） | 16.2 s | 15.6 s | 113 TU **全部缓存命中** |
| 改 `Core/Base.h`（加 token） | 195.1 s | 194.8 s | 113 TU 真重编，-j2 |

比例参考：单线程相对 -j2 约 2×（361s vs 195s 同一 113 TU 集合）。

---

## 3. 单线程基线（后续每项都对比这一行）

| 量 | 值 | 条件 |
|---|---:|---|
| 30 TU 前端 CPU | 76.8 s（14:25 批）/ 70.1 s（14:57 批） | 串行 `-fsyntax-only`，rusage CPU；两批之间什么都没改，差 9% |
| 空构建 `./ya b ya-game-editor` | 5.0 s（xmake 自身 2.43 s） | 无改动 |
| 改一个普通 .cpp（token） | 6.9 / 7.6 s（xmake 4.20 / 4.73 s） | 重编 1 个 unity TU（6 源）+ 链接 |
| 改 `Core/Base.h`（token） | 364.0 / 359.1 s（xmake 360.9 / 356.2 s） | **重编 113 TU + 34 链接** |
| 全量 381 TU 的前端时间总和 | 609.6 s | 串行 `-fsyntax-only` 全量排序那一次；含冷页缓存，作量级参考 |
| 日常构建 `ya-game-editor` 全量重编（131 TU） | 354.7 s | 与上面的 113 TU/361 s 同量级（多的 18 个 TU 是插件/第三方） |

### 3.1 每个仓内头在单个 TU 里的解析代价（inclusive，含子头，三个代表性 TU）

| 头 | game-editor/unity_16 | foundation-core/unity_9 | gui-widgets/unity_4 |
|---|---:|---:|---:|
| Core/Base.h | 660.7 ms | 472.3 ms | 427.4 ms |
| Core/Common/FWD.h | 329.9 | 407.2 | 340.4 |
| Core/Common/FWD-std.h | 330.5 | 64.4 | 86.4 |
| Core/Common/Types.h | 142.5 | 182.8 | 176.2 |
| Core/Reflection/Reflection.h | 137.0 | 178.1 | 172.2 |
| Core/Log.h | 33.2 | 45.5 | 460.6 |
| Core/Math/Math.h | 29.8 | 37.4 | 40.3 |
| Core/Math/GLM.h | 22.4 | 32.0 | 35.7 |
| **Core/KeyCode.h** | - | **0.6** | - |
| Core/Delegate.h | - | 1.2 | - |
| Core/Profiling/Instrumentor.h | 32.1 | - | - |
| RHI/RenderDefines.h | 25.4 | - | 118.8 |
| TU frontend 合计 | 4610 ms | 1548 ms | 2299 ms |

读法：这是 **inclusive**（含它拉进来的子头），同一 TU 内重复包含只算一次，且受包含顺序影响（Log.h 在 33ms 和 461ms 之间变化就是这个原因）。
它回答的是"这个头在这条包含链上占了多少"，**不是**"删掉它能省多少"——删掉的收益是它的 **marginal** 代价，见第 4 节各项。

---

## 4. 逐项实测

### C. Core include 链瘦身（样本：把 `Core/Math/Math.h` 从 `Core/Common/FWD.h` 摘掉）

**改法**：`FWD.h` 删掉 `#include "Core/Math/Math.h"`；用符号扫描找出真正用到 glm 扩展 API 的 35 个文件，在这些文件里显式补 include（必须在任何 glm 头之前，否则 `GLM_ENABLE_EXPERIMENTAL` 不生效）。共 38 文件 / +43 −3 行。

| 量 | 改前 | 改后 | 判读 |
|---|---:|---:|---|
| 改 `Math.h` 会重编的 TU 数 | 113 | **113** | **一点没降** |
| 30 TU 前端 CPU（交替测） | 70.9 / 69.3 s | 69.7 s | 噪声内（±2.7%） |
| 改 `Math.h` 的单线程构建 | 与 `Base.h` 同一 113 TU 集合，基线 361 s | 230.1 s | 同一集合，差值来自当时负载，不能当收益 |

**为什么没降**：`Math.h` 不是只有 `FWD.h` 一条路。`Core/Camera/Camera.h`、`Hierarchy/Node.h`、`Scene3D/TransformComponent.h`、`Core/Math/AABB.h`、`Ray.h`、`ECS/Systems/Components/CameraComponent.h`、`Render3D/Material/PBRMaterial.h`、`Resource/Core/Skeleton.h` 都无条件包含它，而这些头又在每个 TU 的链上。要真正降扇出，得把这些头一起拆（前置声明/拆轻量头），那就是"整条链"的活了。

**顺带测到**：这次改动踩到一个真实的编译错误——`Core/Math/Geometry.cpp` 用了 `glm::length2`（来自 `gtx/norm.hpp`，原本由 `Math.h` 间接带入），补 include 才编过。单点删 include 的成本就是这样：符号不是显式的。

**结论：不值得做**（单点无效：38 文件换来 0 个 TU，构建时间不变）。

### A. PCH（`set_pcheader` → `set_pcxxheader`）

**改法**：在 `Source.xmake.lua` 的 `ya_std_module()` 里加 `add_rules("c++.build.pcheader")` + `set_pcxxheader(.../Core/Base.h)`（选 `Base.h` 而不是 `FWD.h`：它额外带上 `FWD-std.h` 的 24 个 STL 头，这是单 TU 前缀里最重的一块）。每个模块目标一个 PCH（各模块的 `-DYA_XXX_API` 不同，不能共用）。

**已确认它真的生效**（不是"配置里加了"）：实际编译命令行里有

```
-include /…/Core/Base.h -include-pch build/.objs/ya-foundation-core/macosx/arm64/debug/…/cxx/Base.h.pch
```

35 个模块目标各生成一个 43.4 MiB 的 PCH（合计 1.5 GiB）。

| 量 | 没有 PCH | 有 PCH | 判读 |
|---|---:|---:|---|
| 30 TU 前端 CPU（交替两轮） | 69.6 / 72.4 s | 59.8 / 62.2 s | **−14%**，超出噪声 |
| 中位单 TU 前端 | 2322 / 2400 ms | 2006 / 2065 ms | −13.7% |
| 改 `Core/Base.h`（113 TU）单线程构建 | 364.0 / 359.1 s | **458.4 / 501.6 s** | **+27% ~ +39%** |
| 改一个 .cpp（1 个 unity TU + 链接） | 6.9 / 7.6 s | 7.3 / 8.6 s | 噪声内（构建本身 5 s 起步） |
| 空构建 | 5.0 s | 5.9 s | 噪声内 |

**为什么"单 TU 省 14%、整构建反而更慢"**：改 `Base.h` 会让 35 个 PCH 全部失效，每个都要重新解析一遍 `Base.h` 前缀并序列化 43 MiB。从两组数字反推：113 个 TU 省下约 45 s，35 个 PCH 重建花了约 145 s（≈4.1 s/个）。

**盈亏平衡点**：4.1 s ÷ 0.35 s（单 TU 省下的前缀）≈ **单目标 12 个 TU**。本仓只有 4 个目标够（editor 17、render-3d 16、gui-widgets 13、foundation-core 12，合计 58 TU）：只给这 4 个开，冷构建净收益 ≈ 58×0.35 − 4×4.1 ≈ **+4 s**，落在噪声里。

**结论：不值得做**（在本仓"很多小模块"的形态下）。如果面对的是单个大目标（例如 250 TU 的 `ya-testing`——它不是 module，现在吃不到 PCH），PCH 才可能是真收益，但那是另一件事，同样要量。

### D. 冷内联体搬出宽头（样本：`Core/KeyCode.h` 的三个 `toString` switch，约 109 行）

**没有实现，先量它值多少**：用 `-ftime-trace` 在真实 TU（`ya-foundation-core/unity_9`）里读 `KeyCode.h` 自身的 `Source` 事件 = **0.6 ms**。

| 量 | 值 |
|---|---:|
| `KeyCode.h` 在单个 TU 里的解析代价 | 0.6 ms |
| 扇出（调研报告的 68 TU） | 68 |
| 全量可省 | 68 × 0.6 ms ≈ **41 ms** |
| 同一构建的噪声下限 | ±2.7% ≈ ±10 s |

41 ms 比噪声小两个数量级：搬出去无论如何测不出收益，还要多一个 .cpp + 3 个导出符号（并丢掉 `constexpr`）。

**为什么调研报告判它贵**：报告用的是"90 行函数体 × 135 TU"的启发式，把"行数"当成了"解析成本"。实测这个头只有 enum + 三个 switch，解析几乎免费——贵的是模板实例化，不是这种代码。

**结论：不值得做**。

### E. 测试是否进日常构建

用全量 381 个 TU 的串行前端时间按目标拆分（同一批 `./ya b ya-testing ya-game-editor` 的 compile_commands + 构建日志）：

| 分组 | TU 数 | 前端 CPU | 占比 |
|---|---:|---:|---:|
| 生产（editor/render-3d/runtime/gui/core…） | 131 | 284.2 s | 46.6% |
| `ya-testing` | 250 | 325.3 s | **53.4%** |
| 合计 | 381 | 609.6 s | 100% |

`./ya b ya-game-editor` 本来就只有生产那 131 个 TU；测试只在显式点名 `ya-testing`（或 `./ya test`）时才进构建。

**结论：没有可回收的东西**——日常编辑器构建已经不含测试。反过来说，凡是"顺手也把 ya-testing 编上"的流程，一半以上的前端时间花在测试上（250 TU / 325 s），想快就把两者分开。

### B. unity `batchsize` 6 → 3（再试 4）

**改法**：`Source.xmake.lua` 一行，`batchsize = 6` → `3`。改完 xmake 重新生成 unity 文件，对象缓存键全变，等于全量重编。

| 量 | batchsize 6 | batchsize 3 | 判读 |
|---|---:|---:|---|
| unity 桶数（同一批源文件） | 106 | 191 | **+80%** |
| 每桶前端 CPU 总和（串行 `-fsyntax-only`，逐个桶） | **182.5 s** | **315.5 s** | **+73%** |
| 平均单桶 | 1721 ms | 1652 ms | 每桶都还是要付一遍前缀 |
| 最慢单桶 | 3.71 s | 4.12 s | **尾没变短，反而略长** |
| 日常构建（131 TU，1 线程） | 354.7 s | 未测满（多次失败） | — |

**还踩了三颗雷**：换分组后，有三个文件编不过——它们一直靠"同桶里前面的兄弟文件已经 include 过"才成立：`PrefabInstance.cpp`（要 `Scene3D/TransformComponent.h`）、`TaaStage.cpp`（要 `RHI/Core/RenderingInfoUtils.h`）、`AppRenderServices.cpp`（要 `GameRuntime/AppRenderSubsystem.h`）。用逐桶 `-fsyntax-only` 一次扫出全部再一起补，比"编一次修一个"省时间。这三处说明现有 unity 分组在掩盖真实的 include 依赖。

**顺带纠正调研报告的一个前提**：报告说最慢的单 TU 有 19.2 s、所以要把桶拆小。实测那个 19.2 s 是**排名脚本在构建刚结束、页缓存未热时测到的 wall**，里面大半是读头文件的 I/O；同一桶在热态下的 CPU 只有 3.7–3.8 s。也就是说"拆桶来削尾"这件事的前提本身不存在——尾是单个大源文件，不是"6 个源挤在一起"。

**结论：不值得做**。成本是 +73% 前端 CPU 和三个隐藏依赖；收益（更细的并行粒度）在 -j1/-j2 下根本不存在，而最慢桶也没变短。

### F. 对象缓存预算 10 GiB → 20 GiB

**关心的问题**：预算不够时，切配置（debug↔release）会把上一代对象挤掉，切回来就要全量重编。所以直接做一次真实切换。

| 步骤 | 结果 |
|---|---|
| 起点（debug 热） | 缓存 10.0 GiB / 800 对象，预算 10.0 GiB |
| 切 release（`./ya cfg --mode release`）+ 构建 130 TU | **565.9 s**；缓存 1272 → 1458 对象，字节数仍是 10.0 GiB（说明发生了淘汰，但淘汰的是旧的探针代，不是 debug 代） |
| 切回 debug（`./ya cfg --mode debug`）+ 构建 106 unity TU | **28.5 s**，106 个 TU 全部**缓存命中**（对照：真重编是 354.7 s） |

结论：**在这个构建范围内，10 GiB 已经同时装下 debug 和 release 两代对象**，切配置的代价是 28.5 s 的缓存搬运，而不是重编。**不值得改成 20 GiB**。

需要说明的边界：本次范围是日常编辑器构建（131 TU，debug 一代约 1.6 GiB，release 一代约 1.4 GiB）。如果把 `ya-testing` 的 381 TU 也算进来，一代约 3.37 GiB，两代 6.7 GiB——仍在 10 GiB 内，但没有余量；真正会让预算变成瓶颈的是"更多配置同时留存 + 全量范围"，那需要另一组测量，本次没有做。

**顺带测到**：release 构建同样内容要 565.9 s（debug 354.7 s，+60%）——如果日常在两个模式间来回切，这才是更大的成本项。

---

## 5. 总表与建议

### 5.1 六项结论

| 项 | 改前 | 改后 | 结论 |
|---|---|---|---|
| **A** PCH | 单 TU 前端 2322 / 2400 ms；改 `Base.h` 364.0 / 359.1 s | 2006 / 2065 ms；**458.4 / 501.6 s** | **不值得**（单 TU −14%，但改 Core 头 +27~39%） |
| **B** batchsize 6→3 | 106 桶 / 前端 182.5 s / 最慢桶 3.71 s | 191 桶 / **315.5 s** / 4.12 s | **不值得**（+73% 前端 CPU，尾没变短） |
| **C** 删 `Math.h` | 113 TU 扇出 | 113 TU | **不值得**（扇出一点没降） |
| **D** 搬 `KeyCode` 体 | 0.6 ms/TU | —（未实现） | **不值得**（全量 41 ms，低于噪声 250 倍） |
| **E** 测试进日常构建 | 生产 131 TU / 284.2 s | 测试 250 TU / 325.3 s，日常构建本就不含 | **没有可做的** |
| — | （E 的占比来自冷页缓存那一次排名，只用来看比例，不作绝对时间） | | |
| **F** 缓存 10→20 GiB | debug+release 共存，切回 28.5 s | —（未改） | **不值得**（10 GiB 已够） |

**六项里没有一项值得落地。** 有实测正收益的只有 PCH 的单 TU −14%，但它被"每个模块一个 PCH"的成本吃光。

### 5.2 真正值得做的（按证据强度排序）

1. **先确认你的改动是不是真的改了 token**。只改注释/排版时，xmake 对象缓存会 113 个 TU 全命中，单线程构建 **27.0 s**（构建本身 5 s 起步）；加一行真 token 才是 361 s。这条不是建议改代码，是建议改判据：说"改一个头要 6 分钟"之前先看日志里是 `compiling` 还是命中。
2. **并行度**。日志原话（14:29 那次，没设任何 env 的时候）：`jobs=1 (ram base 2: avail 1.2 GiB / total 16.0 GiB, reserve 3 GiB, cpu 10; swap 6.5/8.0 GiB -> spill 0; swap over 3/4, one job less)`。10 核机器被内存/swap 压到 1 个 job；而整个日常构建的前端 CPU 只有 182.5 s（unity 桶部分）。这是唯一能带来数倍差别的地方——355 s 的构建如果真能跑满 8 个 job，wall 会接近总 CPU 时间除以 8。但它不是编译选项，需要单独一组 -j8 对照（本次协议是串行，没做）。
3. **别把 `ya-testing` 塞进日常构建**。测试占全量前端 53.4%（250 TU / 325.3 s），而 `./ya b ya-game-editor` 本来就不含它们——保持分离即可。
4. **（未测，仅算术）PCH 只给单一大目标**：`ya-testing` 是 250 TU 的单目标，一个 PCH 摊到 250 个 TU 上，按实测 −14% 估约 45 s/次全量测试构建。这是 PCH 唯一算得过账的形态，但要另外量（本次没做，不要当成已验证结论）。

### 5.3 本次顺带排掉的三颗雷（建议单独落地，零风险）

换 unity 分组会让三个文件编不过——它们一直靠"同桶里前面的兄弟文件已经 include 过"成立：

| 文件 | 缺的 include | 症状 |
|---|---|---|
| `Framework/Scene/Serialization/PrefabInstance.cpp` | `Scene3D/TransformComponent.h` | `member access into incomplete type 'TransformComponent'` |
| `Framework/Render/Render3D/Common/TaaStage.cpp` | `RHI/Core/RenderingInfoUtils.h` | `use of undeclared identifier 'setFullscreenViewport'` |
| `Applications/GameRuntime/AppRenderServices.cpp` | `GameRuntime/AppRenderSubsystem.h` | `member access into incomplete type 'AppRenderSubsystem'` |

它们不影响当前构建（`batchsize = 6` 的分组刚好把它们放在有兄弟的位置），但会挡住任何"关 unity / 改分组 / 单文件构建"的尝试。补上后 `batchsize 6` 的完整构建仍然通过（本次实测 354.7 s，131 TU）。

---

## 6. 复现

```bash
cd ${workspace_root}-wt-perf          # 分支 recovery/build-speed-lab
git switch recovery/build-speed-lab

# 单线程真构建（单线程证据在日志第一行与 xmake 命令行里）
YA_BUILD_JOBS=1 YA_BUILD_MAX_JOBS=1 ./ya b ya-game-editor

# 固定 30 个最慢 TU 的前端 CPU 基准（先排序，再串行 -fsyntax-only）
.venv/bin/python3 /tmp/perflab/rank.py <某次全量构建日志> /tmp/perflab/slow_base.json
.venv/bin/python3 /tmp/perflab/bench30.py --label x --top 30            # 无 PCH
.venv/bin/python3 /tmp/perflab/bench30.py --label x --top 30 --pch      # 带 PCH

# 逐桶前端 CPU 总和（unity 分组对比用；B 项的判据）
.venv/bin/python3 /tmp/perflab/sumfront.py label

# 单头解析代价（-ftime-trace 的 Source 事件）
.venv/bin/python3 /tmp/perflab/trace_tu.py --tu build/.gens/ya-foundation-core/macosx/unity_build/unity_9.cpp --out /tmp/t.json

# 全桶一次性扫错（换分组后用，避免"编一次修一个"）
.venv/bin/python3 /tmp/perflab/scan.py
```

实验脚本都在 `/tmp/perflab/`（`bench30.py` `sumfront.py` `rank.py` `trace_tu.py` `scan.py` `measure.py` `census.py`），它们依赖 `Script/ya_tools/checks/check_build_speed.py` 的 `split_args/strip_build/target_of` 和仓库的 `.venv`（系统 python3 缺 `tomllib`）。

**注意**：`rm -rf build` 会删掉 checkout owner 记录，之后第一次构建必须带 `--claim-owner`；本次所有单线程数字都不含冷构建，冷构建按组长要求已放弃。




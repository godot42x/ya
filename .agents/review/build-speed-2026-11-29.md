# 编译速度调研（2026-11-29）

> 平台：darwin/arm64（Apple M5）；`${workspace_root}` 指主检出根，`${workspace_root}-wt-perf` 指并行的 perf 检出。

调研对象：YA 引擎主检出 ${workspace_root}（分支 main），XMake mode=debug。
用户诉求：“大部分开发进度被编译速度拖住了，改一点东西就要重编大部分内容”。
本文只做排查与量化，不改配置、不改代码、不建分支。

---

## 0. 结论速览（先看这五条）

1. **“改一点重编大部分”的主因是 Core 基础头的扇出，不是 unity、也不是 ccache。**
   改动 Core/Base.h、Core/Common/FWD.h、Core/Reflection/* 这一类头，会重编 **135 个“生产” TU（占全部 164 个生产 TU 的 82%）**；算上测试 TU 则是 466–529 个。这是最该先动的点。
2. **单个 TU 的时间构成**：前端里 **文件解析/头展开占 47%、模板实例化占 39%**（30 个最慢 TU 的中位数）；后端（代码生成＋调试信息）再占整条编译的 22–23%，其中 DWARF 调试信息本身约 7–8%。
3. **测试代码占全量编译时间的 37%**（ya-testing 250 个 TU = 521.6s / 1392.6s）。但测试是 xmake test 独立 group，日常 ./ya b <app> 不会编它们——这条只在“全量/CI 构建”时才是大头。
4. **PCH 名义上开了，实际等于没开**：全仓只有一处 set_pcheader（C 语言的 knob），而且挂在 ya-engine 这个“唯一 TU 是 Module.cpp”的聚合目标上。对 589 个 .cpp 一个都没生效。
5. **对象缓存（build/.build_cache）已满**：正好卡在 10.0 GiB 预算（924 个对象），按最旧淘汰。切 debug/release 或切分支会互相挤出；跨检出命中率天然很低（884/1020 个 TU 的 cache key 带绝对 -I，只有约 14% 可能共享）。

---

## 1. 口径与前提（先声明，避免误读）

- **机器现状**：测量期间本机同时跑着两条别的 worktree 构建（ya-wt-export、ya-wt-ext 都在编 ya-testing）＋ Ollama，load 在 4–12 之间波动。**绝对耗时（秒）会被抢占放大**；下表里的**比例**（source% / inst% / backend%）是单次编译内部测得的，相对稳定、可跨次比较；绝对 ms 只作量级参考，已标注 load。
- **两个不同口径，全文分开**：
  - -fsyntax-only 的 wall：只测前端（无后端/链接），受 load 影响最大，用于**排序**相对快慢。
  - -ftime-trace 的 Total Frontend / Total Source / Total InstantiateFunction / Total Backend：clang 自己在编译进程内测的，用于**拆分比例**。
- **历史全量构建时间**：build/.build-proofs/*.json 的 schema（artifacts/config/generated/inputs…）**没有 duration 字段**，仓库里没有记录过任何构建耗时；launch.py 也不落时长。唯一可引用的历史数字来自项目记忆 26e729f3：**同机 debug，冷构建 454.7s / 对象缓存热 225.9s（2026-11-02）**。任何新的前后对比必须同时声明 cache/jobs/config，否则不可相减（这是踩过的坑）。
- **“改一处重编 N 个 TU”的来源**：全部由真实 include 图算出（check_build_speed fanout），并用 clang -M 对 9 个跨目标 TU × 4 个探针头做了**自校验，36/36 一致（100%）**，不是凭直觉。
- 复现脚本：Script/ya_tools/checks/check_build_speed.py（见第 8 节），只读，不改构建树。

---

## 2. Q1 — 时间到底花在哪

### 2.1 全量规模（compile_commands.json，589 个编译入口）

- 589 个 TU ＝ **106 个 unity bucket + 483 个单文件 TU**；447 个唯一源文件。
- 全部 -O0 -g -std=c++20 -DYA_BUILD_MODE_DEBUG（589/589）；平均每 TU **30.9 个 -I**（最多 46）。
- **164 个“生产” TU（引擎+应用）+ 425 个“测试” TU**（25 个测试目标）。生产 TU 走 unity（引擎/应用目标），测试 TU 全是单文件（测试不走 unity）。
- 串行编译墙钟总和（-fsyntax-only，无后端/链接，load≈6）＝ **1392.6s**；单 TU 中位 1.94s / p90 3.38s / 最大 23.8s。

按目标分摊（串行墙钟，占全量比例）：

| 目标 | TU 数 | 合计 s | 占比 |
|---|---:|---:|---:|
| ya-testing | 250 | 521.6 | 37% |
| ya-game-editor | 17 | 188.6 | 14% |
| ya-game-runtime | 7 | 111.3 | 8% |
| ya-render-3d-test | 46 | 92.2 | 7% |
| ya-gui-closure-test | 31 | 78.7 | 6% |
| ya-gui-widgets-test | 21 | 51.3 | 4% |
| ya-render-3d | 16 | 39.7 | 3% |
| ya-gui-widgets | 13 | 37.6 | 3% |

> 结论：**测试占 37%**（仅全量/CI 构建相关）；**应用侧最重的是 game-editor（14%）与 game-runtime（8%）**——这两个是日常改 UI/玩法真正会反复编的目标。

### 2.2 前端/头展开/模板占比（对最慢 30 个 TU 做 -ftime-trace）

30 个最慢 TU 的中位数：**文件解析/头展开 source = 前端 47%；模板实例化 inst(fn) = 前端 39%**。后端另占整条编译 22–23%，其中 Total DebugType（DWARF 类型）约 7–8%。

最慢 20 个 TU（前端按 Total Frontend 排序；绝对 ms 受 load≈6 影响，看比例列）：

| # | TU（unity bucket） | 目标 | 前端 ms | source ms | source% | inst(fn) ms | inst% | backend ms | 最贵的若干 repo 头 |
|---:|---|---|---:|---:|---:|---:|---:|---:|---|
| 1 | game-editor/unity_7 | ya-game-editor | 9344 | 4733 | 51% | 3878 | 42% | 2444 | EditorViewportCompositor.h 2229; Types.h 1374; Reflection.h 1363 |
| 2 | game-editor/unity_5 | ya-game-editor | 9101 | 3413 | 38% | 4683 | 51% | 2402 | RuntimeMemorySection.h 1907; App.h 1113; Reflection.h 814 |
| 3 | game-runtime/unity_6 | ya-game-runtime | 8183 | 3499 | 43% | 3408 | 42% | 2668 | RenderRuntime.h 765; Log.h 675; Base.h 624 |
| 4 | game-editor/unity_6 | ya-game-editor | 8130 | 3259 | 40% | 4130 | 51% | 2660 | EditorSpriteAnimationSection.h 1265; Reflection.h 993 |
| 5 | game-editor/unity_8 | ya-game-editor | 7618 | 3729 | 49% | 2962 | 39% | 3583 | Event.h 841; App.h 836; Base.h 829; FWD.h 591 |
| 6 | game-runtime/unity_3 | ya-game-runtime | 7222 | 3026 | 42% | 3181 | 44% | 2379 | HostSceneExtract.h 1195; Base.h 784 |
| 7 | game-editor/unity_4 | ya-game-editor | 7093 | 3323 | 47% | 2856 | 40% | 2510 | EditorFontAtlasTab.h 1104; Reflection.h 877 |
| 8 | game-editor/unity_3 | ya-game-editor | 6951 | 3324 | 48% | 2991 | 43% | 2232 | EditorPlayToolbarTab.h 1137; Reflection.h 906 |
| 9 | game-editor/unity_16 | ya-game-editor | 6880 | 3234 | 47% | 2729 | 40% | 2284 | EditorSelection.h 1208; Entity.h 1206; Base.h 1044 |
| 10 | game-runtime/unity_7 | ya-game-runtime | 6834 | 3615 | 53% | 2841 | 42% | 1759 | AppRenderState.h 1680; RenderRuntime.h 801; Log.h 792 |
| 11 | game-runtime/unity_2 | ya-game-runtime | 6823 | 3035 | 44% | 2780 | 41% | 2382 | App.h 1621; Base.h 782; AppRenderState.h 606 |
| 12 | game-editor/unity_2 | ya-game-editor | 6648 | 3480 | 52% | 2693 | 41% | 1804 | EditorStatsTab.h 1210; Reflection.h 979 |
| 13 | game-runtime/unity_4 | ya-game-runtime | 6406 | 2613 | 41% | 2738 | 43% | 3091 | Log.h 611; App.h 587; Base.h 563 |
| 14 | game-runtime/unity_5 | ya-game-runtime | 6333 | 3579 | 57% | 2480 | 39% | 1574 | GameUIHost.h 1556; UIFrameSnapshot.h 991; AssetRef.h 845 |
| 15 | game-editor/unity_13 | ya-game-editor | 5823 | 2766 | 48% | 2411 | 41% | 1771 | PropertyGraphBuilder.h 665; MetadataSupport.h 659 |
| 16 | render-3d/unity_15 | ya-render-3d | 5746 | 3045 | 53% | 2187 | 38% | 1838 | RenderSharedResourceProvider.h 1414; Base.h 995; FWD.h 514 |
| 17 | render-3d/unity_12 | ya-render-3d | 5690 | 3053 | 54% | 2112 | 37% | 1859 | TerrainProcessor.h 752; RenderRuntime.h 649 |
| 18 | render-3d/unity_2 | ya-render-3d | 5586 | 2901 | 52% | 2152 | 39% | 2193 | LightStage.h 1613; RenderDefines.h 1251; Base.h 1082 |
| 19 | game-editor/unity_15 | ya-game-editor | 5367 | 2645 | 49% | 2105 | 39% | 1653 | EditorUIDesignerSession.h 1234; UIElement.h 756 |
| 20 | WidgetTreeTest.cpp | ya-gui-widgets-test | 5021 | 2176 | 43% | 1702 | 34% | 1675 | WidgetTree.h 1503; Reflection.h 687 |

> 读法：**每个 TU 都先把 Core 那套基础头重解析一遍**（Base.h/Reflection.h/FWD.h/Types.h/Log.h 几乎出现在每一行），再叠加各自模块的重头（如 EditorViewportCompositor.h、AppRenderState.h、WidgetTree.h）。这就是“改一点重编大部分”在时间上的两张脸：**扇出（重编很多 TU）× 每个 TU 都要重解析同一批基础头**。

### 2.3 跨 30 个重 TU 的“头出现总耗时”（含子树，用于排座次，不可相加）

| 头 | 30 个 TU 合计 ms | 单 TU 峰值 ms |
|---|---:|---:|
| Core/Reflection/Reflection.h | 14632 | 1363 |
| GameRuntime/App.h | 12635 | 1621 |
| GUI/Widgets/WidgetTree.h | 11880 | 1503 |
| Core/Base.h | 11599 | 1082 |
| Core/Common/Types.h | 10111 | 1374 |
| Core/Common/FWD-std.h | 9362 | 745 |
| Core/Common/FWD.h | 7452 | 591 |
| Core/Reflection/MetadataSupport.h | 6159 | 659 |
| Core/Log.h | 4881 | 871 |
| RHI/RenderDefines.h | 4466 | 1251 |
| RHI/Core/CommandStream.h | 2789 | 233 |
| Core/Delegate.h | 2684 | 396 |

> **Core 反射/基础簇（Reflection、Base、Types、FWD、FWD-std、MetadataSupport、Log、ValueFacets、Delegate）是每个 TU 的固定税**，且集中在同一组头——这正是要动手的地方。

---

## 3. Q2 — 扇出与重量（改一个头会重编多少 TU）

“TU”＝一个编译入口（unity bucket 算 1 个）。下表拆成**生产 TU（164 个：日常真正会编的）**与**含测试的全量**。注意：日常 ./ya b <app> 只编应用目标，**应以“生产”列为准**；全量/CI 才看“合计”。

| 头 | 生产 TU | 测试 TU | 合计 | 头行数 | 内联函数体行 | 模板 | 权重≈生产TU×体行 |
|---|---:|---:|---:|---:|---:|---:|---:|
| Core/Api.h（仅宏，31 行） | 139 | 390 | 529 | 31 | 0 | 0 | 0 |
| Core/Reflection/ContainerProperty.h | **135** | 349 | 484 | 837 | 90 | 7 | 12150 |
| Core/Reflection/Reflection.h | **135** | 349 | 484 | 469 | 71 | 24 | 9585 |
| Core/Base.h | **135** | 331 | 466 | 85 | 8 | 0 | 1080 |
| Core/Common/FWD.h | **135** | 331 | 466 | ~20 | 0 | 0 | 0 |
| Core/Common/Types.h | 135 | 331 | 466 | ~60 | 0 | 0 | 0 |
| Core/Delegate.h | 135 | 333 | 468 | 252 | 41 | 7 | 5535 |
| RHI/RenderDefines.h | **80** | 212 | 292 | 1774 | 166 | 7 | 13280 |
| Core/KeyCode.h | 68 | 144 | 212 | 282 | 109 | 0 | 7412 |
| RHI/Core/CommandStream.h | 62 | 96 | 158 | 889 | 154 | 2 | 9548 |
| GUI/Widgets/UIElement.h | 61 | 134 | 195 | 874 | 45 | 2 | 2745 |
| GUI/Binding/Reactive.h | 60 | 132 | 192 | 449 | 95 | 3 | 5700 |
| Core/Profiling/Instrumentor.h | 68 | 75 | 143 | 867 | 116 | 0 | 7888 |

**最重要的两个数**：
- **Core 基础头（Base.h / FWD.h / Reflection.h / ContainerProperty.h / Types.h / Delegate.h / Log.h）生产扇出 = 135 / 164 = 82%**。改这类头＝重编 82% 的生产代码。
- 次一级：RHI/RenderDefines.h = 80 生产 TU（49%）；CommandStream.h = 62（38%）。

按“生产 TU × 内联体行”排的重量榜（最该瘦身的头，取 head 25）：

| 头 | 生产TU | 行数 | 体行 | 模板 |
|---|---:|---:|---:|---:|
| RHI/RenderDefines.h | 80 | 1774 | 166 | 7 |
| Core/Reflection/ContainerProperty.h | 135 | 837 | 90 | 7 |
| Core/Reflection/Reflection.h | 135 | 469 | 71 | 24 |
| RHI/Core/CommandStream.h | 62 | 889 | 154 | 2 |
| Core/KeyCode.h | 68 | 282 | 109 | 0 |
| Core/Delegate.h | 135 | 252 | 41 | 7 |
| GUI/Binding/Reactive.h | 60 | 449 | 95 | 3 |
| Core/Profiling/Instrumentor.h | 68 | 867 | 116 | 0 |
| Core/Reflection/PropertyExtensions.h | 135 | 206 | 34 | 4 |
| GUI/Widgets/Theme.h | 128 | 433 | 111 | 15 |
| ECS/Core/ECSRegistry.h | 146 | 319 | 75 | 3 |
| Render2D/TextureTableBatch.h | 52 | 483 | 195 | 4 |
| Core/StackTrace.h | 135 | 83 | 21 | 0 |

（完整数据见 fanout / census 子命令输出；含 213 个扇出≥40 的头。）

---

## 4. Q3 — 该搬去 .cpp 的（逐个判断，附账）

判据：**大块非热路径的内联实现（构造/组装/日志/注册/反射块/工厂）＋ 常量表 ＋ 字符串字面量**，搬走后头里只剩声明，每个 includer 少解析一大段。

| 头 | 现状 | 判断 | 预期收益（口径） |
|---|---|---|---|
| **Core/Reflection/ContainerProperty.h** | 837 行 / 90 体行 / 7 模板 / 135 生产 TU | **该搬**：反射容器的属性访问器/构造等非逐帧实现移 .cpp；模板与必须可见的声明留下 | 每个 includer 少解析 ~90 行体；135 个生产 TU 各减一份，整轮生产构建省数秒~十几秒（按源解析 47% 摊） |
| **Core/Reflection/Reflection.h** | 469 / 71 体 / **24 模板** / 135 | **部分搬**：24 个模板必须留头（或显式实例化到 .cpp）；非模板内联体搬走 | 同上，但收益小于 ContainerProperty（模板占比高、难搬） |
| **Core/KeyCode.h** | 282 / 109 体 / 0 模板 / 68 | **该搬**：键码→名字/字符串查表与内联函数，非常热 → 表与函数移 .cpp | 68 个生产 TU 各少一份；性价比高（体行多、无模板） |
| **RHI/Backend/Vulkan/VulkanUtils.h** | 1539 / **942 体** / 仅 6 TU | **最该搬，但收益有边界**：toVk/fromVk 映射与 std::to_string(Vk*)（第 1103–1474 行，约 370 行纯诊断字符串表）移到 .cpp；管线创建期用的映射也可移。**只影响 6 个后端 TU**，不改 82% 扇出 | 后端目标编译显著变快（单文件最大），但对日常改 Core 无帮助 |
| **RHI/RenderDefines.h** | 1774 / 166 体 / 7 模板 / 80 | **基本不动**：主体是 enum/constexpr（标志位、格式枚举、getPixelSize/isSRGB 等 constexpr）与 operators——**必须留头**（constexpr 求值 + 枚举可见）。可选的只有“把罕用枚举拆成子头” | 直接搬 .cpp 行不通；拆分是另一条路（见 5.4） |
| **RHI/Core/CommandStream.h** | 889 / 154 体 / 2 模板 / 62 | **保留**：push<Command> 是逐帧/逐 draw 的命令录制热路径 | 不能搬，搬了会拖慢每帧 |
| **Core/Delegate.h** | 252 / 41 体 / 7 模板 / 135 | **基本保留**：回调是热路径，模板多 | 少动 |
| **GUI/Binding/Reactive.h** | 449 / 95 体 / 3 / 60 | **先测再动**：GUI 绑定可能逐帧求值，搬前要确认不在每帧热路径 | 待测 |
| **Core/Profiling/Instrumentor.h** | 867 / 116 体 / 0 / 68 | **先测再动**：profiling scope 在开启时是热路径；若 116 行体行是辅助实现而非宏，可部分搬 | 待测 |

**能否“彻底删掉 include”**：只有当 includer 只用指针/引用/返回值时，才能把 #include 换成前置声明。这一步要靠工具逐个头核对（见 5.4），不宜凭感觉批量删。

---

## 5. Q4 — 必须留在头里的（避免下一轮把热路径搬进 .cpp 造成回退）

保留判据（满足任一即留头）：
1. **constexpr 求值**：编译期常量/constexpr 函数（enum 标志位、getPixelSize、isSRGB、operator| 等）。
2. **逐帧/逐 draw 紧循环内的小函数**：命令录制、批处理、绘制回调（CommandStream::push、TextureTableBatch）。
3. **必须在每个 TU 可见的模板**（或改成显式实例化到 .cpp 才可搬）。
4. **热路径用的平凡访问器**（Buffer/Handle/Image/采样器访问、ECS 热访问、GLM 数学）。

**Keep 清单（本轮明确建议保留）**：
- RHI/Core/CommandStream.h 的 push<Command> 及录制内联；
- Render2D/TextureTableBatch.h 的批处理内联（52 个 TU，逐 draw）；
- Core/Math/GLM.h、Core/Math/Math.h（数学，热）；
- RHI/Core/{Buffer,Image,Handle,GpuMemoryClass}.h 的访问器；
- ECS/Core/ECSRegistry.h 的实体/组件热访问；
- RHI/RenderDefines.h 的 enum/constexpr/operators；
- Core/Delegate.h 的调用热路径。

---

## 6. Q5 — 结构手段（逐个给结论）

### 6.1 PCH —— 现在等于没开，值得试点
- 事实：全仓仅 Engine/YA.xmake.lua:232 set_pcheader("./Source/Framework/Core/0_include/Core/Common/FWD.h")；而且是 **set_pcheader（C 语言的 knob，应为 set_pcxxheader）**，挂在 target("ya-engine") 上——该目标唯一源文件是 Module.cpp（unity_ignored）。**对 589 个 .cpp 一个都没生效**（已核实 compile_commands 里没有 -include FWD.h）。
- 收益：source（文件解析）占前端 47%，且 Core 基础簇在每个 TU 都重解析——一个覆盖“稳定 Core 前缀”的 PCH 理论上能砍掉其中一大块。
- 难点/风险：每个模块的导出宏不同（-DYA_<MODULE>_API=...），unity 又按目标分组，所以**只能是“每目标一份 PCH”**，不能全仓共用一份；且 PCH 失效会静默回退。xmake 有 c++.build.pcheader 规则可用。
- 建议：先在 **ya-game-editor（最重、17 个 unity bucket、内部头集稳定）** 单目标试点，量 before/after 前端 ms。

### 6.2 ccache / 对象缓存 —— 已开、已满、跨检出注定低
- 事实：xmake build.ccache 已开；build/.build_cache 正好 **10.0 GiB / 924 个对象**，预算 YA_CACHE_BUDGET 默认 10 GiB，满了按最旧淘汰（Script/ya_tools/build/cache.py）。
- 命中潜力：cache.py 记录 **884/1020 个 TU 的 cache key 带绝对 -I**，所以**跨检出只有约 14% 能共享**，缓存天然“每检出独立”。**切 debug↔release、切分支**会互相挤占 10 GiB → 反复 miss。
- **实际命中率没有任何记录**（schema 无、脚本不落）——无法给出数字。建议在 service.py 构建结束时打一行“命中/未命中/淘汰数”。
- 可做：磁盘允许就把预算提到 15–20 GiB（减少 debug/release 互挤）；但这只改善“清空重构/切分支”，**不改善单 .cpp 编辑**（xmake 本身会跳过没变的 TU，ccache 在此不参与）。

### 6.3 unity 构建 —— 已开（batchsize 6），是双刃
- 现状：引擎/应用目标走 unity，batchsize=6；测试不走 unity（全单文件）。
- 好处：冷构建把 106 次编译摊到更少进程、单个编译器内共享头解析上下文。
- 代价（正是用户痛点之一）：**改一个 .cpp → 它所在 bucket 的 6 个源一起重编（6× 放大）；新增/删除一个 .cpp → 该目标从插入点起所有 bucket 重排重编**（proof 与 plan 里都记过这个坑）。对**头文件改动**，unity 不改变结果（该重编的 bucket 全重编）。
- 可试：把 batchsize 从 6 调到 3——单 .cpp 编辑的放大从 6→3，代价是冷构建编译入口翻倍。先小目标试点测量。

### 6.4 前置声明 / 减少 include —— 收益最大的一批
- 目标：切断 Core/Common/FWD.h → Reflection / Types / Math / Delegate / Trait / TypeIndex / Helper 这条“把重头拖进 135 个生产 TU”的链；Core/Base.h 再经 FWD.h 把整套拖进几乎所有 TU。
- 做法：对只用指针/引用/返回值的类型，在头里用 class X;；把“只要 fwd 声明”的头从 FWD.h 的强 include 列表里摘出去，让真正需要完整定义的地方才 include。这是把“135/164＝82% 扇出”往下压的直接手段。
- 收益：同时降低**扇出**与**每 TU 的 source 解析（47%）**。风险：改 include 要逐个目标编译验证（易漏 include 导致某些 TU 编不过）。建议按模块分批，每批跑一次全量 ./ya b 验证。

### 6.5 C++20 modules —— 现在不值得
- xmake 3.1.2 有 c++.build.modules(.scanner/.builder)；但 clang 现在跑的是 -fno-cxx-modules -fno-implicit-modules。迁移 712 个公开头 + 589 个 TU、且 Apple clang 的 modules 成熟度与 unity/导出宏交织，属**数月级、高工具链风险**的工程。
- 判断：**现在不做**。只有把 6.4 的 include 瘦身做完仍不够时，才重新评估。

---

## 7. Q6 — 构建调度

- **是 -O0 吗？** 是，589/589 -O0。
- **-g 完整开了吗？** 是，589/589 带 -g（完整 DWARF）。它的代价可测：后端占整条编译 **22–23%**，其中 Total DebugType **约 7–8%**、DebugGlobalVariable <1%（两个重 TU 实测：backend 1737/7535ms、2011/9035ms；DebugType 561ms、757ms）。**不建议为提速砍 -g**（丢变量/调试体验，只换 7–8%）。-gline-tables-only 是个可选折中，但本轮因机器被别的构建占满、单样本噪声压过信号，**没测出可信差值，不写数字**。
- **ya-shader / ya-asset 每次构建都跑吗？**
  - **ya-shader：是，但不是重活。** rule("ya.shader.codegen") 挂在 ya-rhi 的 on_prepare，每次 prepare 都跑；生成器内部按输出是否最新做 skip，稳态成本 ≈ **一次 uv+python 子进程启动**（不是零，但非大头；为避免写入 Generated/，本轮未实测其毫秒数，结论依据 Engine/Shader/Shader.xmake.lua 的规则与注释）。
  - **ya-asset：不是。** 构建里没有 asset 生成规则；资产打包只在 ./ya package / AssetCLI 单独跑，不进普通编译。
- **cache.py 命中率/失效原因？** 脚本只管**预算**（10 GiB、FRESH_SECONDS=3600、按最旧淘汰），**不记录也不报告命中率**。可确定的失效来源：①切 mode/branch 导致对象被淘汰；②884/1020 个 TU 带绝对 -I → 跨检出必 miss；③改了头 → 依赖它的 TU 全 miss（与扇出同源）。**建议**：在 service.py 收尾打一行统计（构建成功时读 cache 目录前后对象数/淘汰数）。

---

## 8. 优化清单（按性价比排序，每条：改什么 → 预期收益 → 风险 → 怎么验）

> 顺序＝“收益/成本”从高到低。前三条直击“改一点重编大部分”。

**① 瘦 Core 基础 include 链（FWD.h / Base.h）** —— 最高优先
- 改什么：用前置声明 + 拆分 Core/Common/FWD.h（把 Reflection/Types/Math/Delegate 从“全员强 include”改为按需）；让 Base.h 不再把所有重头拖进每个 TU。
- 预期收益：把 Core 头的生产扇出从 **135/164（82%）** 往下压；同时降低每 TU 的 source 解析（前端 47% 里的大头）。
- 风险：中（漏 include 会让个别 TU 编不过，需分批 + 全量验证）。
- 怎么验：check_build_speed fanout 看 Core/Base.h 生产 TU 数是否下降；./ya b 全绿；对同一 TU 前后 -ftime-trace 比 Total Source。

**② 搬冷内联体出宽头（ContainerProperty / Reflection 非模板 / KeyCode；VulkanUtils 单独看）**
- 改什么：把上述头的非热内联实现（构造/反射组装/查表/字符串）移到对应 .cpp，头里只留声明。
- 预期收益：每个 includer 少解析一份体行；135 个生产 TU 各减一份（整轮生产构建省数秒~十几秒量级，按源解析 47% 摊）。VulkanUtils.h（942 体行）让 6 个后端 TU 显著变快。
- 风险：低–中（要确认搬走的确实非热路径；模板不能搬）。
- 怎么验：census 看体行/模板数变化；-ftime-trace 里该头的 Source 事件 ms 下降；功能回归跑对应单测。

**③ 把“测试”排除出日常/快速构建路径（只影响全量/CI）**
- 改什么：确认日常 ./ya b <app> 不编测试；全量/CI 若嫌慢，可分“只编应用目标”的快速档。
- 预期收益：全量构建里**测试占 37%**（ya-testing 250 TU/521.6s）；把测试从“每次”改成“按需”可省这部分。
- 风险：低（测试是独立 group）。
- 怎么验：按目标统计 TU 时间（fanout/timing 的 per-target 汇总）；对比“含测试/不含测试”构建时长。

**④ 修 PCH（set_pcxxheader，先试点 ya-game-editor）**
- 改什么：把 C knob 换成 C++ knob，并**逐目标**挂 PCH（不是挂在只有 Module.cpp 的聚合目标上）；PCH 头选稳定的 Core 前缀。
- 预期收益：试点目标的前端 source 解析大幅下降（当前 PCH 收益＝0）。
- 风险：中（每目标一份、导出宏/unity 差异、PCH 失效静默回退）。
- 怎么验：同一批 TU 前后 -ftime-trace 的 Total Frontend/Source 对比；确认不是回退。

**⑤ 缓存与 batchsize 微调**
- 改什么：磁盘允许就把 YA_CACHE_BUDGET 提到 15–20 GiB；试 unity batchsize 6→3；在 service.py 加一行缓存命中统计。
- 预期收益：减少 debug/release/切分支互挤；halve 单 .cpp 编辑的 unity 放大；把“命中率”从不可见变可见。
- 风险：低。
- 怎么验：改一个 .cpp 数重编对象数；记录缓存淘汰数；对比切分支后的首次构建时长。

---

## 9. 不值得做（及其理由）

- **C++20 modules**：数月级、高工具链风险，且要先做完 include 瘦身才知道是否真需要。现在不做。
- **砍 -g**：只换 7–8%，却丢变量/调试体验，dev 构建不划算。
- **把 RenderDefines.h 的 enum/constexpr 搬 .cpp**：constexpr/枚举必须留头，搬不动；能做的只有“拆罕用枚举成子头”，收益低于成本。
- **全仓共用一份 PCH**：模块导出宏不同 + unity 分组，做不到；只能逐目标。
- **靠 ccache 救单 .cpp 编辑**：xmake 本身已跳过未变 TU，ccache 在此不参与。

---

## 10. 复现（只读，不改构建树）

脚本：Script/ya_tools/checks/check_build_speed.py（uv run python -m ya_tools.checks.check_build_speed <cmd>，从 Script/ 运行）：

| 子命令 | 产出 |
|---|---|
| config | 构建轴普查：TU 数、unity/单文件、-O/-g/std、-I 数、PCH 现状 |
| census | 每个公开头的行数 / 内联体行 / 模板 / 直接 include 数 |
| fanout | 每个公开头的传递 TU 数（内置 clang -M 自校验） |
| timing --top 20 | 按 -fsyntax-only 排序全部 TU，对最慢的做 -ftime-trace，输出 frontend / source(include) / inst(fn) / backend 拆分与每个 TU 最贵的 repo 头 |

自检：fanout 的 include 图已对 9 个跨目标 TU × 4 个探针头与 clang -M 比对 **36/36 一致**。parse_trace 只认 clang 的 Total <category> 汇总事件（避免嵌套 Instantiate* 求和爆表），Source 用 b/e 配对并按 Engine/Source|Shader 前缀区分仓内头与 SDK。

> 提醒：timing 在满负载机器上很慢（本机被另两条 worktree 构建占满时约 15–20 分钟）；绝对 ms 受 load 影响，跨次只比比例。

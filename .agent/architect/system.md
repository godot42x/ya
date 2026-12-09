# 系统

整体应用的骨架：范围、应用形态、分层、职责域与全局条款。
条款格式、状态与权限见 [README](README.md)。

## 范围

- 纳入：`Engine/Source/Framework`、`Engine/Source/Applications`，以及 shader 生成链 `Engine/Shader`。
- 不纳入：构建与开发工具（`Script/`）、测试与示例项目。它们使用契约，不属于任何域。

## 应用形态

| 形态 | 入口 | 说明 |
| --- | --- | --- |
| 游戏运行时 | ya-game-runtime | 运行一个游戏项目 |
| 编辑器 | ya-game-editor | 在游戏运行时之上提供编辑能力 |
| GUI 应用 | gui profile | 只含 GUI 产品线的独立应用，如 GUIWorkbench |

构建维度由 `ya_profile`（engine / gui）与 `ya_linkage`（shared / monolith）选择。
组装产物（ya-engine 兼容聚合、ya-runtime 等可执行目标）不属于任何域。

## 分层

| 层 | 域 | 含义 |
| --- | --- | --- |
| 应用层 | RT、ED | 组装各域，选择后端与产品能力 |
| 引擎服务层 | APP、RES、WORLD、PHYS、RENDER、GUI、AUDIO、SCRIPT | 可复用的引擎能力 |
| 平台抽象层 | RHI | 图形接口；具体后端是它的实现 |
| 基础层 | CORE | 不含任何上层概念的基础设施 |

层与层之间、域与域之间的依赖方向只由条款约束。
引擎服务层内各域的关系多数尚未裁决，见“待裁决”。

## 职责域

| 前缀 | 域 | 范围 | target | 覆盖 |
| --- | --- | --- | --- | --- |
| SYS | 全局 | 跨域规则（本页） | — | 覆盖 |
| [CORE](domains/core.md) | 基础 | 日志、反射、通用值与文档、资产身份、文件与平台封装 | ya-foundation-core | 部分 |
| [RHI](domains/rhi.md) | 图形接口与后端 | 图形 API 抽象、平台无关后端部分、具体后端、shader 生成链 | ya-rhi、ya-rhi-backend-common、ya-rhi-vulkan | 部分 |
| [RES](domains/resource.md) | 资源 | 资产元数据与注册表、CPU 导入、GPU 资源运行时 | ya-resource-core、ya-resource-loader、ya-resource-runtime | 部分 |
| [WORLD](domains/world.md) | 世界 | ECS、节点层级、场景数据、生命周期与序列化、组件联动 | ya-ecs-core、ya-ecs-systems、ya-component-linkage、ya-hierarchy、ya-scene-core、ya-scene-runtime、ya-scene-serialization、ya-scene-2d、ya-scene-3d | 部分 |
| PHYS | 物理 | 3D 与 2D 物理 | ya-physics、ya-physics-2d | 未建立 |
| [RENDER](domains/render.md) | 渲染 | 渲染资源、渲染图、2D 与 3D 渲染、世界到渲染的适配 | ya-render-resources、ya-render-graph、ya-render-2d、ya-render-3d、ya-render-ecs-adapters | 部分 |
| [GUI](domains/gui.md) | GUI | 控件、布局、绑定、合成、宿主与工具 | ya-gui-widgets、ya-gui-compose、ya-gui-host、ya-gui-tooling、ya-gui-framework（聚合） | 部分 |
| APP | 应用框架 | 应用内核、控制接口、模块管理 | ya-app-kernel、ya-app-control、ya-module-manager | 未建立 |
| SCRIPT | 脚本 | Lua 脚本运行时与绑定 | ya-script-lua | 未建立 |
| AUDIO | 音频 | 音频播放 | ya-audio | 未建立 |
| RT | 游戏运行时 | 产品应用循环、生命周期与自动化 | ya-game-runtime | 未建立 |
| ED | 编辑器 | 编辑会话、工作区与编辑工具 | ya-game-editor | 未建立 |

域的划分与 target 归属是设计决定。新增、拆分、合并或改名 target 时，同步修改本表。
覆盖状态：未建立 → 部分 → 覆盖。域页创建后，在本表链接。

## 协议

| 前缀 | 协议 | 参与域 | 覆盖 |
| --- | --- | --- | --- |

尚无协议页。跨越所有权边界、带生命周期、时序或线程前提的交接建协议页，参与方数量不是判据。

## 全局条款

SYS-DEP-01 至 07 于 2026-11-15 获用户批准。
偏差核对于 b94f92923，来源为各 xmake.lua 的 add_deps 与源码 #include。lint:target-deps 接入前，“成立”只代表这次人工核对。
业界对照见 [references/industry-dependency-survey.md](references/industry-dependency-survey.md)。

### SYS-DEP-01 引擎服务层、平台抽象层与基础层不依赖应用层

- 状态：成立（批准 2026-11-15）
- 规则：RT、ED 之外的域不依赖 ya-game-runtime、ya-game-editor，也不包含 GameRuntime/、GameEditor/ 下的头文件。不设条件编译的例外。
- 理由：应用层只是组装者；下层一旦认识应用，就无法被其他应用复用。编辑器需要的信息由编辑器侧注册提供。
- 业界：Godot 4.3 的 scene/ 对 editor/ 有 16 处包含，全部在 TOOLS_ENABLED 内；Bevy v0.15 没有引擎 crate 依赖编辑器。本条比 Godot 严格。
- 验证：lint:target-deps（待接入）
- 偏差：无（核对于 b94f92923）

### SYS-DEP-02 CORE 不依赖其他任何域

- 状态：成立（批准 2026-11-15）
- 规则：ya-foundation-core 只依赖第三方库，不依赖任何引擎 target，也不包含其他域的头文件。
- 理由：CORE 被所有域依赖，它的任何上层依赖都会成环或把上层概念带给全部模块。
- 业界：Bevy v0.15 的 bevy_utils 与 bevy_reflect 由 cargo 强制没有上层依赖；Godot 4.3 的 core/ 有 3 处无条件包含 servers/ 与 scene/，是反例而非模板。
- 验证：lint:target-deps（待接入）
- 偏差：无（核对于 b94f92923）

### SYS-DEP-03 引擎服务层只依赖 RHI 接口，具体后端只在应用层选择

- 状态：目标（批准 2026-11-15）
- 规则：
  - 引擎服务层不依赖具体后端 target（当前为 ya-rhi-vulkan），也不包含具体后端的头文件或图形 API 头文件。
  - 后端的选择与注册只发生在应用层。
  - 需要与后端互操作时（如外部 SDK、调试工具），经 RHI 提供的不透明句柄。
- 理由：后端差异需要留在后端内部。上层直连某个后端后，另一后端只能靠条件编译或重复实现接入。
- 业界：Godot 4.3 的 servers/ 与 scene/ 都没有包含 drivers/vulkan，Vulkan 驱动只在 platform/ 创建，互操作经 RenderingDevice::get_driver_resource 返回的不透明句柄。Bevy 的抽象层是外部库 wgpu，与本项目自建 RHI 不同构，不作对照。
- 验证：lint:target-deps（待接入）；review
- 偏差：
  - target：ya-render-resources、ya-render-2d、ya-render-3d、ya-resource-runtime、ya-gui-compose、ya-gui-host、ya-gui-framework 依赖 ya-rhi-vulkan。
  - Render/Render3D：Deferred/ViewOverlayStage.cpp、RenderRuntime.cpp、Services/OffscreenTaskService.cpp、Services/RenderDiagnosticsService.cpp、Forward/ForwardViewStage.cpp、Forward/ForwardRenderPipeline.cpp 包含 VulkanRender.h。
  - Resource/Texture/AssetTextureHelpers.cpp 包含 vulkan_core.h。

### SYS-DEP-04 RES 不依赖世界、渲染管线与界面

- 状态：成立（批准 2026-11-15）
- 规则：
  - RES 只依赖 CORE 与 RHI，不依赖 WORLD、PHYS、RENDER、GUI、AUDIO、SCRIPT。
  - RES 可以依赖 APP 提供的纯接口（如调度与任务队列），不依赖 APP 的实现。
  - RHI 依赖只用于 GPU 资源运行时（ya-resource-runtime）；ya-resource-core 与 ya-resource-loader 不依赖 RHI。
- 理由：资源被场景、渲染与编辑器共同使用，反向依赖会形成环。元数据与 CPU 导入需要能在无 GPU 的工具与测试中运行。依据归档计划 [module-boundary-cleanup](../plan/archive/module-boundary-cleanup/plan.md) 的模块 charter。
- 业界：Bevy v0.15 的 bevy_asset 只依赖 bevy_app、bevy_ecs、bevy_reflect、bevy_tasks、bevy_utils，不依赖 bevy_render；GPU 侧资源由 bevy_render 侧定义。可依赖 APP 接口这一条即出自 bevy_asset 依赖 bevy_app。
- 验证：lint:target-deps（待接入）
- 偏差：无（核对于 b94f92923）

### SYS-DEP-05 WORLD 不依赖 GUI 与 RENDER

- 状态：目标（批准 2026-11-15）
- 规则：WORLD 的 target 不依赖 GUI 与 RENDER 的 target，也不包含 GUI/、Render3D/、Render2D/ 下的头文件。界面与渲染的数据由它们自己读取世界，不由世界持有。
- 理由：世界数据需要在无渲染、无界面的场景下单独运行和测试；渲染与界面只读取世界。
- 业界：两家在这里分歧。Bevy v0.15 的 bevy_ecs、bevy_transform、bevy_hierarchy 不依赖 bevy_render 与 bevy_ui，界面是世界之上的插件。Godot 4.3 的节点树即界面容器：scene/main 与 scene/2d 有 10 处无条件包含 scene/gui。本条选 Bevy 的方向，因为本项目的 GUI 是可独立交付的产品线（SYS-DEP-06）。
- 验证：lint:target-deps（待接入）
- 偏差：
  - target：ya-scene-core 依赖 ya-gui-widgets。
  - Scene/Core：include/Scene/Core/SceneWidgetEntry.h 包含 GUI/Layout；SceneWidgetEntry.cpp 包含 GUI/Widgets。

### SYS-DEP-06 GUI 不依赖游戏能力与 3D 渲染

- 状态：成立（批准 2026-11-15）
- 规则：GUI 不依赖 WORLD、PHYS、RES、SCRIPT、AUDIO、应用层，以及 RENDER 中的 ya-render-3d、ya-render-graph、ya-render-ecs-adapters。可以依赖 ya-render-resources 与 ya-render-2d。
- 理由：GUI 是可独立交付的产品线（gui profile），它的闭包不能带入游戏与 3D 渲染。依据同 SYS-DEP-04。
- 业界：本条没有对应的主流先例，是本项目的产品决定。Bevy v0.15 的 bevy_ui 依赖 bevy_render、bevy_sprite、bevy_core_pipeline 与 bevy_ecs，Godot 4.3 的 scene/gui 有 16 处包含 scene/main，两者的 UI 都不独立于引擎。不依赖 3D 渲染一项与两家一致：bevy_ui 不依赖 bevy_pbr，Godot 的 scene/gui 不包含 scene/3d。
- 验证：lint:target-deps（待接入）；test:ya-gui-closure-test
- 偏差：无（核对于 b94f92923）

### SYS-DEP-07 PHYS 不依赖 RENDER、GUI 与应用层

- 状态：成立（批准 2026-11-15）
- 规则：PHYS 的 target 不依赖 RENDER、GUI 与应用层。可视化数据由 PHYS 定义接口、由上层实现并注入；上层也可以读取 PHYS 的公开组件自行绘制。
- 理由：物理模拟需要在无渲染环境中运行；可视化是调用方的需求。当前物理调试绘制由 RENDER 适配层读取 PhysicsBodyComponent 实现，属于后一种情况。
- 业界：Jolt v5.2.0 的 DebugRenderer 是只依赖 Jolt 自身类型的纯虚接口（DrawLine、DrawTriangle 等），由宿主引擎实现，最接近本条。Bevy v0.15 的 bevy_transform 不依赖 bevy_render，反向由 bevy_gizmos 承担。Godot 4.3 只有 1 处残留（godot_soft_body_3d.cpp 包含 rendering_server.h，文件内未使用），软体渲染数据经 PhysicsServer3DRenderingServerHandler 注入。
- 验证：lint:target-deps（待接入）
- 偏差：无（核对于 b94f92923）

### SYS-PROTO-01 失败必须有具名出口，不得静默降级

- 状态：提议（2026-12-08）
- 规则：一个请求无法完成时，只允许三种出口：返回具名拒绝（带原因，调用方能判定）、以非零退出码终止、或写一条带签名的 Error 日志后终止当前操作。以下四类一律算违例：用空对象或默认值顶替失败并继续；断言之后继续执行；以恒真的返回值掩盖失败；把同一条内容事实放在每帧路径上无条件重复上报。
- 理由：静默降级把「没做」变成「看起来做了」——画面少一块像没做那个效果、保存把内存里的实体写回去让数据永久消失、恒 true 的加载让失败永远看不见。这类失败没有栈、没有红行，只能靠人回忆；而人回忆不起来，代价落在后来有人照着假象去修一个不存在的缺陷上。
- 验证：review；具名拒绝与非零退出可由 test:<用例> 覆盖；每帧重复上报由 lint:run-log 的 spam 判据判红。
- 偏差：待核（状态为提议，未做全量核对）。三处历史实例已修：`92b1e8773` 材质池越界在断言后仍按全局索引写入、`f5f706ee2` 加载失败被空场景顶替使方法恒为 true、`04d865495` 档位不被设备支持时由断言陷阱改为启动失败。
- 关联：CORE-IO-01（物理路径接口命中即拒绝，不静默绕开）

## 待裁决

下列问题尚未形成条款。裁决后写成条款，并从本节删除。

1. RENDER 是否可以依赖 PHYS：ya-render-ecs-adapters 依赖 ya-physics（Render/Adapters/Debug/PhysicsDebugDraw.cpp）。
2. 2D 是否可以依赖 3D：ya-physics-2d 与 ya-scene-2d 依赖 ya-scene-3d；ya-render-3d 依赖 ya-scene-2d。
3. RENDER 读取世界的位置：ya-render-3d 直接依赖 ya-ecs-core、ya-ecs-systems 与 ya-scene-*；是否只经 ya-render-ecs-adapters 读取。
4. WORLD 是否可以依赖 GPU 资源运行时：ya-scene-core、ya-scene-serialization、ya-ecs-systems 依赖 ya-resource-runtime，并间接带入 RHI 与具体后端。
5. WORLD 内部方向：ya-scene-core 依赖 ya-scene-3d，核心依赖了具体维度。
6. GUI 与 APP 的上下关系：ya-gui-host 依赖 ya-app-kernel 与 ya-app-control。
7. 平行规则来源：Script/ya_tools/checks/ya_module_lint.py 的禁用 include 表是另一份手写依赖规则，需与本页条款合并为一份。
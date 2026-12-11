# GPU 资源模型与 RenderGraph 联合重构进展

> 2026-07-18：后续顶层 FrameGraph orchestrator、frame resource、typed pass parameters、
> descriptor binding 与 Forward 全量迁移统一转入
> `../frame-graph-orchestrator-migration/`。本文保留截至接替点的历史进展；其中“Deferred
> 主链由 RenderGraph 执行”仅表示 graph-backed execution，不表示 Stage 隐藏 owner 和顶层编排已完成。

本文件承接 `todo.md` 中不再适合作为待办项维护的阶段进展、迁移备注和调查结论。

## 当前状态

- 资源模型层：buffer factory 迁移已基本完成，image/view/sampler 新工厂与 ownership 规则已成型
- 状态跟踪层：`ResourceStateTracker` 已成为统一收口方向，legacy layout 真相已开始退场
- graph core：已有 declaration/compiler/registry/executor 骨架，并已能承接真实 utility/runtime pass
- runtime 主线：Deferred attachment/intermediate owner、shadow image handoff、共享 buffer、point-shadow cull 与 directional/point raster recording 已统一进入主图/state plan
- 当前风险：startup/runtime 暴露的问题已经从“简单崩溃”转向“submit-time lifetime、imported subresource state、replacement 边界”这类真实主路径约束

## 当前阻塞

- offscreen/environment preprocess 的执行模型已经做过代码核查：当前保持独立 offscreen scheduler + direct execute 更合理；剩余风险集中在 imported subresource range、submit-time 生命周期与 runtime state/source-result 边界，而不是“要不要并进 shared executor”
- graph registry replacement 已可用，但还需要继续压实与 runtime frame boundary、deferred deletion 和 startup/shutdown 的一致性

## 下一步

1. `Phase 10 / 删除剩余 compatibility adapter` 现在应视为已到停止线：当前代码审计没有再发现值得做 source/result state 拆分的高收益切口，继续动 `cubemapTexture` 大概率只会围绕字段名做低收益清理
2. 若后续继续动 environment preprocess，本轮优先级应放在 job 内部资源/状态 contract 或 dedicated graph execute 收口，而不是把 `OffscreenTaskService` 并进 Deferred/Postprocess 共用的 shared executor
3. 在 `Phase 10` 两个开放调查都收口后，下一优先级应回到真正能推进主路径的实现项，而不是继续在 environment/skybox compat 表面做机械清扫

## 最新验证

- 2026-07-16：`shadow 开关和分辨率变化` 与 `SSAO 开关` 这两条 runtime 验证项现在也补成了和前几批一致的版本化 smoke。新增 `.agents/plan/render-resource-and-graph-refactor/shadow-smoke.automation.json` 后，当前工作树已实际跑通 `shadow.quality=high + shadow.directionalEnabled=false + shadow.resolution=3072` 这条组合路径，并产出 `/tmp/shadow-smoke-2026-07-16.png`（sha1 `5f5c72326d8027282481ef82b0e2d9aec828843d`）；截图里地面的方向光阴影已被移除，但局部光照和环境反射保持正常，说明 toggle 与 shadow-resource rebuild 边界在当前基线下可用。与此同时，新增 `.agents/plan/render-resource-and-graph-refactor/ssao-disabled-smoke.automation.json` 后，`smoke.deferred.ssao.enabled=false` 这条路径也已实际跑通，并产出 `/tmp/ssao-disabled-smoke-2026-07-16.png`（sha1 `80d72f99f32432782c4e6e14fae2a0f4f1980d2f`）；截图里接触阴影相对默认 Deferred 基线明显减弱，说明 SSAO override 已确实作用到运行时。两条运行对应的 `Engine/Saved/Logs/YA-2026-07-17_05-10-21.log` 中没有 `Validation Error`、`VUID-` 或 `[Error]`。
- 直接收益：`todo.md` 底部此前剩下的两个高价值 runtime toggle 项现在终于也有了固定 config、固定机位、固定抓图帧和当前工作树证据。后续如果继续动 shadow resource rebuild、Deferred light/SSAO 输入、postprocess 输出或 editor screenshot 观察面，不需要再临时去改本地 editor 配置或手搓一条一次性命令。
- 当前停止线：这一步仍然没有把更后的 `关键截图基线对比` 或 extension 相关运行项提前勾掉，也没有把 shadow 全链路实现层面的 owner/lifetime 问题宣称已完结。当前补齐的是“toggle/override 路径可复用、可回归”的 runtime smoke 证据；真正更高层的实现收口仍要继续围绕 runtime/shutdown/registry boundary 往下做。

- 2026-07-16：`screenshot/readback` 与 `shutdown 无 validation/lifetime error` 这两条 runtime 验证项现在也有了一条更贴近主计划关切边界的联合 smoke。新增 `.agents/plan/render-resource-and-graph-refactor/shutdown-readback-smoke.automation.json` 后，当前工作树已实际跑通 `HelloMaterial + editor screenshot target + frame 180 presentation readback + frame 220 graceful shutdown` 这条路径，并产出 `/tmp/shutdown-readback-smoke-info-2026-07-16.png`（sha1 `33ecc9cf14d4eb085dea24c5288a93b70d63fef3`）。同一次 `info/warn` 运行里，日志明确出现了 `Saved screenshot`、`Automation requested graceful shutdown after frame 220` 和 `Application exited successfully`，同时 `Engine/Saved/Logs/YA-2026-07-17_05-06-03.log` 中没有 `Validation Error`、`VUID-` 或 `[Error]`。这说明当前 graph-backed presentation readback、PNG 写出、readback buffer finalize、deferred deletion flush 和退出链在同一条自动化路径上已能稳定协同工作。
- 直接收益：底部持续审查项里此前还保守挂着的 `screenshot/readback` 与 `shutdown 无 validation/lifetime error` 现在终于有了比“短帧退出无崩溃”更强的当前态证据，而且这条 smoke 后续可以直接复用来盯 `presentation output`、imported final-state、readback buffer、shutdown 清理与 DDQ flush 的交界，不需要每次再手拼一条临时命令。
- 当前停止线：这一步没有顺手把 `shadow` 或 `SSAO` 的独立开关 smoke 一并宣称完成，也没有把更后的 `关键截图基线对比` 提前勾掉。当前落档的是“editor screenshot readback + graceful shutdown” 这条高价值联合路径；更细的视觉对比和 shadow/SSAO 单项开关仍需后续分别补证据。

- 2026-07-16：在退出链已经有 shutdown/readback 联合 smoke 证据的基础上，`RenderRuntime::shutdown()` 的 owner teardown 顺序又补实了一步。此前 runtime 会先 `shutdownRuntimeServices()`，其中包含 `ImGuiManager::shutdown()` 与 `ResourceRegistry::clearAll()`，然后才销毁 active pipeline；这让 graph executor、postprocess/shadow/viewport 等仍归 pipeline 持有的运行态对象，要和已经清掉的 runtime service / registry 交错退场。现在 shutdown 会先在需要时显式 `waitIdle()`，再先 `shutdownActivePipeline()` 与 debug render system，最后才走 `shutdownRuntimeServices(/*bRenderAlreadyIdle=*/true)`、`_deleter.clear()` 与 backend destroy。这样 pipeline/graph/stage owner 会先于 runtime service/cache 退场，退出链上的 owner 顺序终于更接近当前代码现实里的资源依赖方向，也与前面持续压实的 deferred deletion / registry replacement 边界更一致。
- 直接收益：这一步没有扩大成新的 shutdown 架构设计，但它确实把一个真实的 teardown 顺序缝隙收紧了：active pipeline 不再在 `ResourceRegistry::clearAll()` 之后才开始析构，后续如果继续看 shutdown validation、presentation/readback finalize、registry clear 与 provider/deleter 的交界，观察到的问题会更像真实 owner 关系，而不是被过早清 runtime service 的顺序噪音掩盖。
- 当前停止线：这次没有宣称 runtime shutdown 已经彻底摆脱全局 `waitIdle()`，也没有把 pipeline switch、scene/play-mode teardown 或更细的 submission retirement contract 一并解决；它只修正了 runtime 总退出链上“pipeline 比 runtime services 更晚退场”的当前不一致。

- 2026-07-16：`RenderRuntime::applyPendingRenderPipelineSwitch()` 这条 runtime 主边界也从“帧开始前整机 idle”收紧回了现有 frame-boundary contract。此前 render runtime 会在 `renderFrame()` 一进来就先切 pipeline，并在 switch 内直接 `_render->waitIdle()`；但代码复盘确认 Vulkan 当前 `flightFrameSize = 1`，而 `RenderRuntime::beginFrameCommandBuffer()` 调用的 `_render->begin()` 已经会在每帧起点等待上一帧 fence、flush `DeferredDeletionQueue` 并完成 swapchain acquire。现在 pipeline switch 改为发生在 `prepareFrame()` 成功之后，也就是已经经过这套标准帧边界同步之后；switch 自身不再额外做全局 idle，而是继续只负责旧 pipeline teardown、新 pipeline init 与 viewport 状态回放。
- 直接收益：这一步没有把 pipeline switch 宣称为“完全无同步成本”，但它确实去掉了一次落在主热路径最前面的保守全局等待。后续如果继续看 pipeline switch、registry replacement、presentation/imported wrapper 或 debug viewport 的交界，看到的行为会更接近现有 per-frame fence + DDQ contract，而不是先被 `waitIdle()` 把所有潜在时序差异抹平。
- 当前停止线：这次结论依赖的是当前 Vulkan `flightFrameSize = 1` 与单帧 fence wait 语义，没有顺手把 Forward/Deferred 各自内部的 shadow/resource rebuild `waitIdle()` 一并删除，也没有把将来多 frames-in-flight 下的 switch 语义提前假定为已经成立；它只收掉了当前 render runtime 主帧入口上一处已经被既有 frame-boundary contract 覆盖的全局等待。

- 2026-07-16：shutdown 主链里 `shutdownRuntimeServices()` 的内部 contract 也收得更明确了。此前 `RenderRuntime::shutdown()` 已经在最外层根据 `bRenderAlreadyIdle` 决定是否先做一次全局等待，并在 active pipeline teardown 之后调用 `shutdownRuntimeServices(/*bRenderAlreadyIdle=*/true)`；但 `shutdownRuntimeServices()` 自己仍保留一条“如果还没 idle 就再 wait 一次”的私有分支，尽管当前代码里已经没有任何调用面会走到它。现在这个 helper 改为无参，并显式断言 `_forwardPipeline/_deferredPipeline` 已经先退场，再执行 `ImGuiManager::shutdown()` 与 `ResourceRegistry::clearAll()`。这样 shutdown 的等待责任继续只留在最外层 `shutdown()`，runtime services 这层不再保留一个实际上不会被使用的第二套 idle 语义。
- 直接收益：这一步不是新的大行为改动，但它把前面已经收紧过的 owner teardown 顺序进一步固化成代码 contract。后续如果再审 shutdown/readback、registry clear 或 provider/deleter 交界，不需要再分心判断“runtime services 会不会自己再做一套等待”；等待责任和 teardown 顺序现在都集中在同一处。
- 当前停止线：这次没有改 `RenderRuntime::shutdown(bool)` 对外保留的 `bRenderAlreadyIdle` fast-path，也没有把更高层 `AppLifecycle::quit()` / runtime shutdown 调用链一并重写；它只删除了私有 helper 中已经失效的备用分支，并把“pipeline 必须先退场”固化成断言。

- 2026-07-16：Forward / Deferred 的 shadow resource rebuild 也开始从“refresh 内层再整机 idle 一次”收紧回现有 frame-boundary contract。代码时序复盘确认，两条 pipeline 的 `applyPendingResourceRefreshes()` 都是在 `RenderRuntime::prepareFrame()` 成功之后、也就是 `_render->begin()` 已经完成当前帧 fence wait / DDQ flush / acquire 之后执行；而且 shadow refresh 发生在当前帧第一次真正录制 shadow pass 之前。此前两条路径即便已经处在这套标准帧边界之后，只要命中 `ShadowResources` refresh 且旧 shadow image 存在，仍会再 `_render->waitIdle()` 一次，然后才 destroy/init shadow resources。现在这层内置全局等待已删除，refresh 继续只负责旧 shadow owner 退休与新资源创建，等待责任回收到已有的 frame-boundary sync。
- 直接收益：这一步没有把 shadow rebuild 宣称为“彻底不需要同步”，但它确实让 Forward/Deferred 和上一批 pipeline switch 一样，更一致地依赖当前单 flight Vulkan 后端已经存在的帧边界 fence contract。后续如果继续看 shadow resolution change、disable/enable、pipeline switch 或 registry replacement 的交界，观察到的行为会更接近真实 owner 替换语义，而不是先被 refresh 内层的 `waitIdle()` 全部抹平。
- 当前停止线：这次结论同样依赖当前 Vulkan `flightFrameSize = 1` 与 refresh 发生在 `begin()` 之后的时序，没有把未来多 frames-in-flight、OpenGL 路径或更细的 resource-retirement contract 一并提前假定为已成立；它只删除了当前帧边界已经覆盖掉的那层 shadow refresh 内置全局等待。

- 2026-07-16：Phase 0 里“可重复行为基线”这条现在终于不再只是口头成立了。除了已经落档的 Deferred / Forward 默认截图基线与 postprocess smoke，本轮继续把代码里早就支持、但计划目录里还没有版本化入口的两条行为型 smoke 补成了固定 config：`.agents/plan/render-resource-and-graph-refactor/viewport-resize-smoke.automation.json` 和 `pipeline-switch-smoke.automation.json`。前者固定在 frame 50 触发 `960x540` viewport resize，并在 frame 180 抓 editor screenshot；后者固定在 frame 50 从默认 Deferred 切到 Forward，并在 frame 180 抓切换后截图。两条命令都已在当前工作树实际跑通，分别产出 `/tmp/viewport-resize-smoke-2026-07-16.png`（sha1 `bd77997218ebe8ba88e97b80903626b1b6e57381`）和 `/tmp/pipeline-switch-smoke-2026-07-16.png`（sha1 `24578fd8b15569e66fbcfb53be888a3cf04b7bbd`）；截图里前者保持 Deferred 正常出图，后者确认 runtime 已稳定切到 Forward 且 PBR 球体仍保有环境反射。这样后续再动 registry replacement、pipeline switch、viewport attachment rebuild、postprocess output 或 editor screenshot 链时，不需要每次重新手拼 CLI 覆盖，也不用再把“代码支持但没有版本化入口”误当作计划已落地。
- 直接收益：`todo.md` 里 Phase 0 的“后续资源或 graph 迁移有可重复行为基线”现在终于有了更完整的当前态支撑；底部持续审查项里与当前现实已经对齐的 `make b t=HelloMaterial`、Forward/Deferred 固定帧运行、viewport resize、bloom/postprocess/ACES 与 Forward/Deferred switch 也可以按既有证据勾正，不再让计划文件继续暗示这些入口还不存在或尚未打通。
- 当前停止线：这一步仍然没有把 `shadow`、`SSAO` 单独开关、`screenshot/readback` 和 `shutdown 无 validation/lifetime error` 一并宣称完成。当前补齐的是高复用、与当前主线最相关的版本化 smoke 入口和计划现实对齐；更高层的 shutdown/resource-lifetime 证明仍需要后续继续做针对性验证，而不是借这次文档收口顺手过度勾选。

- 2026-07-16：`make test` 这条默认单元测试门禁现在已经重新回到真实可用状态，并且当前代码下是全绿的。修正 Makefile 空 `--gtest_filter=` 伪成功之后，本轮继续清掉了三个会阻塞默认测试集的真实问题：其一是 `FMath::build_transform_mat3()` 与现有 2D helper/test 约定不一致，导致 `MathTest.BuildTransformMatrix3x3` 失败；其二是 standalone `Scene` 在没有 `App/SceneManager` 的测试环境里会把自身误判为 invalid，导致 `SceneSerializerTest.SkyboxCubemapPathsRoundtrip` 在 `getRootNode()/createNode3D()` 阶段异常退出；其三是 `OffscreenAsyncTest.QueueOffscreenJobPublishesRecordedKeepAliveResources` 使用 `0x1` 假 `RenderImage`，在 offscreen 结果回写 keepalive 时踩穿了 `retainedResources` 成员访问。现在这三处都已修正，`make test` 已通过 164 tests / 21 suites。
- 直接收益：提交前“至少跑真实单元测试”这条基础门禁终于恢复可信，而且不用再靠人工记忆避开几个已知假失败点。后续如果继续按计划推进 runtime/registry/shutdown 主线，`make test` 至少不会再因为空 filter、standalone scene 无效语义或 offscreen 测试替身问题给出误导性结果。
- 当前停止线：这一步只恢复了默认单元测试门禁，没有替代 `make b t=HelloMaterial`、固定帧 smoke、editor 冒烟这些提交前剩余验证项；如果要形成提交，还需要继续补构建和运行侧证据。

- 2026-07-16：`make test` 入口修正后的第二轮现实也已经补齐了。之前默认 `make test` 因为空 `--gtest_filter=` 实际会跑 0 tests；修正 Makefile 后，当前它会真正执行 `ya-testing` 默认测试集。随后暴露出的首个数学回归 `MathTest.BuildTransformMatrix3x3` 已修复：`FMath::build_transform_mat3()` 现在按现有 2D helper/test 约定直接生成组合矩阵，`MathTest.BuildScaleMatrix3x3:MathTest.BuildRotateMatrix3x3:MathTest.BuildTranslateMatrix3x3:MathTest.BuildTransformMatrix3x3` 已 4/4 通过。
- 直接收益：默认测试入口不再是假阳性，而且当前至少已经去掉了一个会污染后续验证的基础数学红灯。后续继续以 `make test` 作为提交前门禁时，不会再被 `build_transform_mat3()` 这类低层错误干扰更高层渲染/序列化问题的判断。
- 当前停止线：这条记录只对应第二轮调查时的中间状态；随后 `SceneSerializerTest.SkyboxCubemapPathsRoundtrip`、`OffscreenAsyncTest.QueueOffscreenJobPublishesRecordedKeepAliveResources` 也都已修复，当前完整结论以上面的最新验证为准。

- 2026-07-16：`make test` 这条 runtime/test 入口也按代码现实补正了。此前 Makefile 的 `test` 目标会无条件展开成 `xmake r $(t)-testing --gtest_filter=$(r_args)`；当 `r_args` 为空时，GoogleTest 实际收到的是 `--gtest_filter=`，结果表现成“构建成功、运行成功，但 0 tests”。现在 `make test` 只在显式提供 `r_args` 时才追加 `--gtest_filter=...`，默认会直接运行 `xmake r $(t)-testing`；因此 `make test` 终于重新代表“运行该 testing target 的默认测试集”，而不是一个悄悄吞掉所有测试的伪成功入口。
- 直接收益：这一步直接命中 `todo.md` 里还挂着的 `make test` 证据项，也顺手修掉了一条会误导提交前验证的基础工作流问题。后续无论是 agent 按要求跑单元测试，还是人工在本地用最短命令验证当前工作树，都不会再因为空 filter 得到“0 tests passed”的假阳性。
- 当前停止线：这次只修了 Makefile 包装入口，没有改 `xmake test` task、测试分组策略或 CI 结构；如果后续要细化“默认全量测试”与“快速回归子集”的分层，还应在构建工作流层单独设计，而不是再把空 filter 行为当作默认入口。

- 2026-07-16：editor 的 “New Scene” 路径也补上了和 lifecycle 同步的 owner 边界语义。此前 `EditorLayer` 里 File -> New Scene 会在 frame task 中无条件 `render->waitIdle()`，然后直接 `SceneManager::setEditorScene(scene)`；这和前面已经收紧过的 `AppLifecycle::loadScene()/unloadScene()` 不一致，意味着当当前根本没有 scene 时，编辑器里新建空场景仍会先做一次空转全局等待。现在这条路径只在 `SceneManager::hasScene()` 为真时才 quiesce render；真正替换现有 editor scene 的 New Scene 仍保留等待，而“当前没有 scene”的新建请求则不再多等一次。
- 直接收益：这一步继续沿着当前高优先级的 lifecycle / runtime owner 边界往下压，而不是扩散到新的系统设计。editor 侧最常见的一条 scene replacement 入口现在终于和 app lifecycle 主路径对齐，不再因为旁路实现而把已经收掉的空转等待重新带回来。
- 当前停止线：这次没有把 editor 所有 scene 操作都重写成统一走 `AppLifecycle`，也没有改 `SceneManager::setEditorScene()` 本身的生命周期协议；它只修正了 New Scene 这一条显式旁路入口上的无条件等待。

- 2026-07-16：startup scene 入口也顺手补掉了一处会污染 runtime/shutdown 验证的空路径缝隙。此前 `AppLifecycle::init()` 会无条件 `loadScene(app, resolveStartupScenePath(app._ci))`，而 `AppLifecycle::loadScene()` 对空字符串没有特殊处理，于是 `--scene=` 或空默认 scene 配置会先尝试读取空路径，再由 `SceneManager` 打出 load failure 并 fallback 到 empty scene。现在 init 只在 startup scene path 非空时才触发加载，同时 `AppLifecycle::loadScene()` 也会把空路径视为 no-op；并补了 `AppLifecycleTest.LoadSceneIgnoresEmptyPathWithoutCreatingFallbackScene` 锁住“无 scene 启动/切换”不应制造伪失败日志或隐式空场景替换。
- 直接收益：这一步虽然很小，但它直接服务于当前高优先级的 startup/runtime/shutdown 主线。后续再验证 “无 scene 退出是否保持正确 idle contract” 时，不需要先吞一段和真正问题无关的 scene parse 错误；automation / smoke 里显式要求空 scene 也终于有了干净语义。
- 当前停止线：这次没有改 `SceneManager::loadScene()` 自己对非法非空路径的 fallback 行为，也没有把 scene startup policy 扩展成新的配置选项；它只把“空路径就是不加载 scene”这个最低限度 contract 补回入口层。

- 2026-07-16：app 退出链上的 render-idle 前提又补实了一步。此前 `AppLifecycle::quit()` 会先调用 `unloadScene(app)`，然后无条件走 `RenderRuntime::shutdown(/*bRenderAlreadyIdle=*/true)`；但我们前面已经把 `AppLifecycle::unloadScene()` 收紧成“仅当前确实有 scene 时才 `waitIdle()`”。这意味着在“当前根本没有 scene”的退出路径上，quit 仍会假定 render 已经 idle，并跳过 runtime shutdown 自己的等待。现在 quit 会先记录退出前是否真的持有 scene；若没有 scene，便在清理 app-level deleter 与 runtime shutdown fast-path 之前显式 `waitIdle()`，从而把 `shutdown(true)` 的前提重新补回代码现实。
- 直接收益：这一步继续命中 `shutdown 无 validation/lifetime error` 和 runtime/shutdown consistency 主线，而不是去做一层外围整理。退出路径现在不再依赖“unloadScene 总会先 quiesce render”这个已经失效的旧前提；无 scene 退出也会在销毁 editor/system/runtime 相关 owner 前先把 GPU 工作停稳。
- 当前停止线：这次没有改 `RenderRuntime::shutdownRuntimeServices()` 的默认等待语义，也没有扩大到 scene load / pipeline switch / play-mode teardown 的更细 fence/retirement contract；它只修正了 quit fast-path 对上游 idle 前提的错误复用。

- 2026-07-16：`RenderGraphResourceRegistry` 的 imported keepalive 刷新路径又收紧了一步：当 imported texture / buffer 继续指向同一组 `retainedResources` 时，registry 现在不再把“完全没变的 keepalive vector”先退休再重新挂回。之前这条路径即使 owner 集合完全相同，也会在每次 `sync()` 时把旧 vector 送进 `DeferredDeletionQueue`，下一帧再 flush 掉一批实际上没有任何生命周期变化的空退休；现在仅在 keepalive 集合真的变化时才退休旧引用，同时补了 `RenderGraphCoreTest.ResourceRegistryDoesNotRetireImportedBufferKeepAliveWhenOwnerIsUnchanged` 和 `RenderGraphCoreTest.ResourceRegistryDoesNotRetireImportedTextureKeepAliveWhenOwnerIsUnchanged` 锁住这个 no-op refresh contract。
- 直接收益：这一步命中的不是 execute-path 小清理，而是 plan 当前高优先级的 registry/lifetime 边界。像 Deferred frame/light/skinning UBO、shadow graph imported buffer、以及其他每帧重复 import 同一 owner 的路径，不再平白制造 `DeferredDeletionQueue` 噪音；真正的 replacement / owner 变更仍保持原有安全退休语义。
- 当前停止线：这次没有改 imported resource 的 replacement 判定，也没有把 shutdown / pipeline switch / scene teardown 这些更高层 owner 边界一并收掉；它只消除了“keepalive 完全未变却仍反复退休”的 registry no-op 生命周期 churn。
- 2026-07-16：`todo.md` 里挂着的 `resize physical resource replacement` 现在也按代码现实勾正了。当前 `RenderGraphCoreTest.ResourceRegistryReplacesResourcesWhenDescriptorsChange` 已直接覆盖 persistent texture extent 变化和 persistent buffer size 变化的 registry replacement 行为，和这条待办想验证的“desc change 驱动物理资源替换”是一回事；继续把它保留成未完成，只会误导后续优先级判断。
- 直接收益：计划文件重新和当前 test reality 对齐，后续如果继续补 replacement 方向，应把精力放在 runtime resize/shutdown 的真实边界，而不是重复追一个 core contract 已经落地的 checkbox。

- 2026-07-16：对剩余 runtime `waitIdle()` 边界又做了一轮代码级复盘，目前没有继续发现像前几批那样可直接证实的“无旧 owner 仍先整机等待”子场景。具体看下来，`RenderRuntime::applyPendingRenderPipelineSwitch()` 只会在 runtime 已经初始化、且当前 active pipeline 已存在时由 GUI/automation 改写 `_pendingRenderPipeline` 后触发；它随后马上 `shutdownActivePipeline()` 并重建另一条 pipeline，确实处在旧 pipeline owner 切换边界上。`RenderRuntime::shutdownRuntimeServices()` 也同样仍位于 runtime service/backend 生命周期销毁链上，不是一个“当前没有任何服务对象却误等一次”的空路径。换句话说，当前剩下这些 `waitIdle()` 更多是还没细化 submit/fence 退休语义的真实生命周期边界，而不是像 shadow refresh / 空场景 load-unload / inactive play-mode stop 那样的明显空转等待。
- 直接收益：这一步没有新增代码改动，但它把我们接下来该做什么说清楚了：当前主线不该再机械扫 `waitIdle()` 调用点本身，而应把注意力放回“这些真实边界是否能被更细的 owner / submission completion contract 替代”。这能避免继续为了删除 `waitIdle()` 而删除 `waitIdle()`，也让后续优先级重新回到 runtime/shutdown/registry 语义本身。
- 当前停止线：这次结论并不声称 pipeline switch、runtime shutdown 或 scene/play-mode teardown 已经是最终形态；只是基于当前代码现实，尚未找到新的低风险空转子场景可以像前几批那样直接收掉。后续若继续推进，需要新的证据来证明某个等待已经被上游 quiesce 覆盖，或者先补更细的 fence/retirement 语义，否则不应为了“表面减少 `waitIdle()`”去硬改真实 owner 边界。
- 2026-07-16：runtime / simulation -> editor 的 play-mode 退出边界上，也继续收掉了一层“其实并不在 play mode”时的空转全局等待。此前 `AppLifecycle::stopRuntime()` / `stopSimulation()` 只要当前 `appState` 分别是 Runtime / Simulation，就会先无条件 `render->waitIdle()`，随后再调用 `SceneManager::exitPlayMode()`；但 `SceneManager::exitPlayMode()` 在 `_playScene` 不存在时本身就是 no-op，只会把 active scene 指回 editor scene 并返回 false。这意味着如果上层状态与 scene manager 的 play-mode 持有状态已经不同步，或某条恢复路径已经提前退出了 play mode，这两条 stop 路径仍会先让整台 device 全局 idle，尽管并没有旧 play-scene owner 需要 teardown。现在两条路径都只在 `SceneManager::isInPlayMode()` 为真时才等待；真正涉及 play-scene 退出的 runtime/simulation stop 仍保留等待，而“不在 play mode”的空路径则不再先做一次全局 idle。
- 直接收益：这一步继续压的是 lifecycle / mode-transition 边界，而不是回到 execute-path 或 facade 清理。play-mode stop 的同步语义现在进一步贴近真实 owner contract：只有当前确实持有 play-scene、即将 exitPlayMode 时才 quiesce GPU；空 stop 路径不再被一刀切地按“先全局等一次”处理。
- 当前停止线：这次没有删除真实 play-mode exit 边界本身的 `waitIdle()`，也没有声称 scene replacement、pipeline switch 或 runtime shutdown 已具备更细的 submit/fence 退休语义；只是在“当前不在 play mode”这个可证实的子场景下去掉空转等待。后续若继续推进，仍应围绕真正持有旧 play-scene / render owner 的 mode transition 与 shutdown 边界逐条审。
- 2026-07-16：scene load/unload 这条生命周期边界上，也精确收掉了一层“根本没有 scene 可替换/销毁时”的空转全局等待。此前 `AppLifecycle::loadScene()` 在 editor 态下只要不是刚从 runtime/simulation 切回，就会先无条件 `render->waitIdle()`；`unloadScene()` 也同样在调用 `SceneManager::unloadScene()` 前先等待一次，即便当前 `SceneManager` 根本没有 active scene。这样首次加载场景、或已经卸空场景后再次 unload/load 这类路径，也会先让整台 device 全局 idle，但实际上并没有旧 scene 资源需要 quiesce 后再替换/销毁。现在两条路径都只在 `SceneManager::hasScene()` 为真时才等待；真正涉及当前 scene teardown/replacement 的 load/unload 仍保留等待，而“当前没有 scene”的空路径则不再先做一次全局 idle。
- 直接收益：这一步继续压的是 runtime/scene lifecycle 边界，而不是回到 execute-path 或 facade 清理。scene 切换的同步语义现在更贴近真实 owner contract：只有当前 scene 确实存在、即将被 unload/replace 时才 quiesce GPU；空场景下的 load/unload 请求不再被一刀切地按“先全局等一次”处理。
- 当前停止线：这次没有删除 scene replacement / teardown 边界本身的 `waitIdle()`，也没有声称 play-mode exit、pipeline switch 或 runtime shutdown 已具备更细的 submit/fence 退休语义；只是在“当前没有 scene”这个可证实的子场景下去掉空转等待。后续若继续推进，仍应围绕真正持有旧 scene / render owner 的 mode transition 与 shutdown 边界逐条审。
- 2026-07-16：Forward / Deferred 的 shadow resource refresh 这条边界上，又精确收掉了一层“没有旧资源可退休时”的空转全局等待。此前两条 pipeline 在 `applyPendingResourceRefreshes()` 里只要命中 `ShadowResources` refresh，就会先无条件 `_render->waitIdle()`，哪怕当前根本还没有任何 shadow depth image 存在；这意味着第一次启用 shadow、或“尚未创建过 shadow 资源但设置路径先请求 refresh”这类场景，也会先把整台 device 全局停住一次，但实际上并没有旧的 shadow image / view 需要 quiesce 后再销毁。现在两条路径都只在 `_shadowResources.depthImage` 已存在时才等待；真正涉及旧 shadow owner 退休的 disable / resolution rebuild / enabled-state replacement 仍然保留等待，而“首次创建前没有旧资源”的 refresh 则不再先做一次空转全局 idle。
- 直接收益：这一步继续压的是 runtime/shadow resource rebuild 边界，而不是回到 execute-path 的碎清理。shadow refresh 的同步语义现在更接近我们真正要的 owner contract：只有在旧 shadow image 确实存在、即将被 destroy/recreate 时才 quiesce GPU；纯首次创建路径不再被一刀切地按“先全局等一次”处理。
- 当前停止线：这次没有删除 shadow rebuild 边界本身的 `waitIdle()`，也没有声称 Forward/Deferred 的 shadow refresh 已经彻底 graph 化或具备更细的 submit/fence 退休语义；只是在“无旧资源可销毁”这个可证实的子场景下去掉空转等待。后续若继续推进，仍应围绕真正持有旧 shadow owner 的 resolution change / disable / pipeline switch 边界逐条审。
- 2026-07-16：Deferred pipeline frame preparation 里残留的默认 skybox primitive 查询也进一步前移了。此前 `DeferredRenderPipeline::updateStageFrameInputs()` 在给 `ViewportOverlayStage` 组装 skybox frame input 时，只要场景里存在可渲染 skybox，就会临时通过 `PrimitiveMeshCache::get().getMesh(EPrimitiveGeometry::Cube)` 现取默认 cube mesh，再按场景里是否有显式 skybox mesh 去覆盖；这让 Deferred 每帧 stage input preparation 虽然已经显式化到 pipeline，但默认 skybox 路径仍在 frame preparation 里摸全局 primitive cache。现在 pipeline 在 `initPipelineState()` 时就缓存默认 skybox cube，后续 frame input 只消费缓存结果或场景显式 mesh，不再在每帧 preparation 期查询 primitive singleton。
- 直接收益：这一步继续压的是 Deferred 主链“frame preparation 只组装显式输入，不顺手回头查全局 primitive 资源”这条现实 contract，而且它紧接着前几批 execute cleanup，把同一条 skybox/overlay 主线从 graph pass 内延伸到 pipeline frame setup。这样 `ViewportOverlayStage` 的 skybox 输入来源更清楚：要么来自场景已解析 mesh，要么来自 pipeline 初始化时锁定的默认 cube，而不是每帧临时回查 global cache。
- 当前停止线：这次只收了 Deferred 默认 skybox mesh 这一条 frame-preparation primitive query，并没有把 `waitIdle()` 边界问题强行和它打成一批，也没有把 Forward 的同类 skybox default mesh 查询一起扫掉；下一优先级仍应回到更硬的 runtime/shutdown/registry boundary，而不是继续把所有 setup-time global query 机械清空。
- 2026-07-16：Deferred Viewport Overlay 的 execute/prepare 路径里，对 debug render service 的“按需回调查询”也进一步收成了显式 stage state。此前 `ViewportOverlayStage` 虽然已经通过 `Services` 注入 debug render system，但在 `refreshPipelineFormats()`、`prepare()`、`drawOverlay()` 和 GUI 路径里仍会反复调用 `_getDebugRenderSystem()` 取回引用；这不再是直接摸 singleton，但 deferred overlay execute path 依旧没有完全只消费 init/prepare 后的显式成员。现在 stage 在 `init()` 时就缓存 `DebugRenderSystem*`，后续只消费缓存指针，不再在 graph 常驻 stage 的执行期反复走 service 回调。
- 直接收益：这一步继续压的是 `todo.md` 里 “graph execute 是否还有全局查询” 的更严格现实 contract，而且它与前两批 Deferred execute cleanup 是同一条线：让 overlay stage 的执行期尽量只依赖已经同步好的成员状态。到这里，Deferred overlay 这条 graph-backed 路径在 primitive mesh 和 debug service 两侧都更接近纯 state consumer。
- 当前停止线：这次只把 `ViewportOverlayStage` 内部的 debug render service 访问前移成 cached pointer，并没有把 `RenderRuntime -> getDebugRenderSystem()` 这类更外层 service 提供方式整体改成新的 owner/interface，也没有把 Forward overlay 的同类依赖一起打包；后续若继续推进，应优先围绕更高价值的 runtime/shutdown/registry boundary，而不是继续把所有 service accessor 机械扫平。
- 2026-07-16：Deferred Viewport Overlay 这条 graph execute 路径里残留的 execute-time primitive singleton 查询也继续前移了。此前 `ViewportOverlayStage::drawOverlay()` 在真正录制方向 gizmo 的 cone / cylinder draw 前，仍会临时通过 `PrimitiveMeshCache::get()` 现取 mesh；这让 deferred 主图里的 overlay graph pass 虽然已经吃 frame snapshot 和 stage state，但一到方向 gizmo 录制时仍会在 graph pass 期回头摸全局 primitive cache。现在 `ViewportOverlayStage::init()` 会预先缓存 direction cone / cylinder，`drawOverlay()` 只消费缓存结果，不再在 graph 录制期查询 primitive singleton。
- 直接收益：这一步继续压的是 `todo.md` 里 “graph execute 是否还有全局查询” 这条现实 contract，而且它和上一批 Deferred Light 一样，直接作用在 Deferred 主图常驻 stage 的 execute path。Deferred overlay 现在更接近纯 state consumer：graph execute 时只依赖准备好的 frame snapshot、debug system 和 cached primitive mesh，不再边录制边查全局 primitive 资源。
- 当前停止线：这次只收了 Deferred `ViewportOverlayStage` 里 direction gizmo 这条 execute-time primitive query，没有把 Forward overlay 的同类 `PrimitiveMeshCache::get()`、也没有把更高层的 debug system service 访问一起扩成同一批；后续仍要按主线价值逐条审，避免把 Deferred/Forward/global service 一锅端。
- 2026-07-16：Deferred Light 这条 graph execute 路径里残留的 execute-time primitive singleton 查询也已前移。此前 `LightStage::execute()` 虽然已经只消费当前帧 descriptor set 和 GBuffer snapshot，但在真正录制 fullscreen lighting draw 时，仍会通过 `PrimitiveMeshCache::get().getMesh(EPrimitiveGeometry::Quad)` 现取一次全屏 quad；这让 deferred 主图 execute callback 虽然表面不再自己 `::get()`，其下游 stage execute 仍在 graph pass 录制期摸全局 primitive cache。现在 `LightStage::init()` 会预先缓存这张 fullscreen quad，`execute()` 只消费缓存结果，不再在 graph 录制期查询 primitive singleton。
- 直接收益：这一步继续压的是 `todo.md` 里 “graph execute 是否还有全局查询” 的现实 contract，而且比 presentation 那条更接近 Deferred 主链。Deferred Light pass 现在更像一个纯粹的已同步 state consumer：graph execute 时只绑定 pipeline / descriptor / cached mesh，然后录制 draw，不再顺手回头查全局 primitive 资源。
- 当前停止线：这次只收了 Deferred Light 这条 execute-time primitive query，并没有把 `ViewportOverlayStage`、Forward overlay 或其他仍在 stage execute 内部查 `PrimitiveMeshCache` 的路径一起打包进来；后续仍需按主线价值逐条审，不把所有 primitive 查询一锅端进同一批。
- 2026-07-16：presentation graph execute 这条路径里残留的 singleton / 外层 render 查询也已开始前移到 execute 边界之外。此前 `RenderRuntime::renderPresentationPass()` 的 graph execute 回调会在 pass 内直接做 `ImGuiManager::get()`，并再次查询 `_render->getAPI()` 来决定是否提交 Vulkan ImGui draw data；这让 presentation pass 虽然已经 graph-backed，但 execute callback 仍在自己摸全局/外层状态。现在这些查询在建图前就准备成显式上下文：execute callback 只消费已捕获的 `ImGuiManager*`、`App*` 和 `bSubmitImguiToVulkan`，不再在回调内部重新取 singleton 或 render API。
- 直接收益：这一步继续压的是 `todo.md` 里 “graph execute 是否还有全局查询” 这条现实 contract，而不是再去做一刀 owner 字段整理。presentation 这条 runtime 常驻 graph 执行边界现在更接近我们想要的形态：pass callback 只录制当前帧工作，不再顺手从全局环境拉状态。
- 当前停止线：这次只收了 presentation pass 这条明确存在 singleton / render 查询的 execute callback；它不代表所有 graph execute 都已经完全不依赖外层对象，像 stage/pipeline 仍通过预先同步好的成员状态录制 draw 的路径仍会继续存在，后续需要按真实 contract 逐条审。
- 2026-07-16：point-shadow cull 这条真实主链也开始直接消费 imported buffer final-state，而不再额外插一个只为“把 draw inputs 先转到图外可读状态”的空 graph pass。此前 `PointShadowCullPass::dispatch()` 会在 compute cull pass 后追加一个无 execute 内容的 `Point Shadow Draw Inputs` pass，只是为了把 `drawCommands` 收成 indirect-read、把 `visibleInstances` 收成 shader-read，然后再回到 graph 外的 `drawIndexedIndirect()` / descriptor consumer。现在这两个 imported buffer 直接在 import 时声明最终状态：draw-command buffer 收到 `IndirectCommandRead`，visible-instance buffer 收到 `ShaderRead`；空 pass 与死掉的 raw-import helper 一起删除。
- 直接收益：上一批 imported buffer final-state contract 不再只停留在 screenshot readback 这种外围 consumer，而是立刻落到 point-shadow compute cull 这条运行时主路径上。graph 的结束边界现在能直接表达“cull pass 写完以后，图外下一段录制需要什么 buffer state”，不必再靠一个伪 pass 把状态计划拐回去。
- 当前停止线：这一步只把 point-shadow cull 这条已经明确存在图外 buffer consumer 的路径改成 final-state 驱动；它没有把所有 imported buffer callsite 都统一成显式 final state，也没有声称 point-shadow 之外已经不存在类似的 graph 外 buffer state seam，后续仍需继续按真实 consumer 逐条审。
- 2026-07-16：RenderGraph 里 imported buffer 这条 contract 现在也开始补 final-state 收口，而不再只支持 initial-state seed。此前 imported texture 在 graph 结束后已经会回到声明的 `finalLayout`，但 imported buffer 仍只有 `initialState`；像 screenshot readback 这种 graph 内 `TransferDst`、graph 外立即 map/read 的路径，结束后并没有一条显式的 `TransferWrite -> HostRead` barrier。现在 `RGImportedBufferDesc` 新增可选 `finalState`，executor 在 pass 执行完后会对 imported buffer 做同样的末端状态收口；同时 screenshot readback buffer 已显式声明 `HostRead` final state，并新增 `RenderGraphCoreTest.ExecutorRestoresImportedBufferFinalStateAfterTransferPass` 锁住行为。
- 直接收益：这一步继续压的是 plan 里一直挂着的 imported buffer state / shutdown consistency，而不是再去做一刀 owner 字段整理。graph-backed readback、copy output 和后续任何“graph 内写 buffer、graph 外继续消费”的路径，现在终于和 imported texture 一样，有了清晰的末端 state contract。
- 当前停止线：这次只补了 imported buffer final-state 的 graph core contract 和 screenshot readback 这条高价值 consumer；它还没有把所有 imported buffer callsite 都逐条声明 final state，也没有把 runtime/shutdown 上更高层的 owner/replacement 边界问题一并算作已完成。
- 2026-07-16：shutdown 主链里又补掉了一层已经被上游 owner 切换边界覆盖的全局 `waitIdle()`。当前 `AppLifecycle::shutdown()` 会先 `unloadScene(app)`，而这条路径本身已经在 `AppLifecycle::unloadScene()` 内对 render 做过一次全局 idle；随后它紧接着调用 `RenderRuntime::shutdown()`，旧实现又会在 `shutdownRuntimeServices()` 里再做一次全局 idle，期间没有新的 GPU submit。现在 `RenderRuntime::shutdown()` / `shutdownRuntimeServices()` 新增了显式 `bRenderAlreadyIdle` 入口，并让 `AppLifecycle::shutdown()` 在 scene 已 quiesced 的这条调用链上走 `shutdown(true)`，从而保留默认安全语义，同时避免退出路径上的第二次无效全局等待。
- 直接收益：这一步继续压的是 plan 里点名的 startup/shutdown consistency，而不是再去做一刀 owner 字段整理。现在 app 退出这条链上的 render quiesce 语义更清楚：scene unload 负责把当前场景相关 GPU 工作先停稳，runtime shutdown 则继续负责服务/pipeline/backend 的销毁，不再把同一批已静止的工作再等第二次。
- 当前停止线：这次没有把 `RenderRuntime::shutdownRuntimeServices()` 的等待直接全删掉；默认调用仍然会等待，只有当前这条已经由上游证明 idle 的退出链显式选择 fast path。这样不会把别的未来调用点默认带入“必须事先已经 idle”这个隐含前提。
- 2026-07-16：`RenderGraphResourceRegistry` 这条当前主线又补上了一层更符合资源/状态分层的 imported-texture contract：当 graph import 明确绑定到同一份 shared `IImage` owner 时，仅 `initialLayout/finalLayout` 变化不再触发 texture entry replacement。之前 registry 会把 imported image 的 layout contract 也当成“物理资源身份”的一部分比较，这会让同一份 shared imported image 在只变更 layout seed/final contract 时也重新构造 `RenderImage` 壳；现在 replacement 判定改成“shared image-backed import 只要 image/view/view-range/view-desc/非 layout 身份字段不变，就复用现有 registry entry”，同时补了一条 `RenderGraphCoreTest.ResourceRegistryKeepsSharedImportedTextureWhenOnlyLayoutContractChanges` 来锁住这个行为。
- 直接收益：这一步收的不是某个单独 runtime case，而是 plan 当前反复提到的 imported initial/final state 与 registry replacement 边界。后续像 presentation、postprocess input、viewport snapshot、shared environment 这类已经以 shared image owner 作为真相的 import 路径，即使 layout contract 需要调整，也不会再平白触发一次 registry resource replacement。
- 当前停止线：这次没有去扩大成“所有 imported image 的 layout 变化都绝不 replacement”。对于没有 shared image owner、完全依赖 `ImportedImageDesc` 自己导入 native handle 的路径，layout 仍然保留在 replacement 判定里，避免把一条更宽的语义改动混进这一批。
- 2026-07-16：Phase 0 里最后缺着的 Forward 默认场景截图基线现在已经正式落档。沿用 `.agents/plan/render-resource-and-graph-refactor/forward-baseline.automation.json` 这条版本化命令，在 `HelloMaterial + PBR 球体观察机位 + screenshot.frame=1500` 口径下，本地成功产出 `/tmp/forward-baseline.png`（sha1 `5f69831a3228c6fd752fdc5893457bf529f82c49`），截图里可以直接看到 PBR 球体表面的天空盒反射，因此这次 capture 已满足此前用来对齐 IBL / environment reflection 的验证目标。
- 直接收益：这一步补完的是 `todo.md` Phase 0 明确缺失的 Forward baseline，而不是把工作继续扩成 Forward 主链迁移。到这里，Deferred / Forward 两条默认场景截图基线都已经有了固定 automation config、固定机位和固定帧号，后续再看主路径视觉回归时，不需要先区分“是 Deferred graph 改坏了”，还是“Forward 自己原本就没有稳定基线”。
- 当前停止线：这不代表 Forward 主路径已经达到 Deferred 的 graph 化程度，也不代表 `todo.md` 里更后的 `关键截图基线对比` 已经完成。当前只完成了“Forward 默认场景截图基线存在且可复现”这一项；下一优先级应回到真正推动主线的实现项，而不是继续在 Forward 上做与主计划无关的顺手清理。
- 2026-07-16（同日较早阶段）：Phase 0 里的默认场景截图基线曾先推进到“Deferred 已正式落档、Forward 入口固定但仍被 runtime 问题阻塞”的状态。当时新增了 `.agents/plan/render-resource-and-graph-refactor/deferred-baseline.automation.json` 与 `forward-baseline.automation.json` 两份 config，并按 `debug-review` 里已经验证过的 `HelloMaterial + PBR 球体观察机位 + screenshot.frame=1500` 口径执行。Deferred 命令成功产出 `/tmp/deferred-baseline.png`（sha1 `6d6073190c39007cd70d5fd9dc1481a99ce67e64`）；Forward 命令则在切到 Forward 后稳定复现 descriptor-stage、Unlit shader、geometry-shader validation 失败，没能跑到抓图帧。
- 直接收益：那一步先把 Forward baseline 的缺口从“信息缺失”收窄成了“有固定入口且有明确阻塞点”，为后面的 unblock 修复提供了稳定复现口径。
- 当时停止线：那一阶段还不代表 Forward baseline 已完成，也不代表 `Forward/Deferred switch` 的验证问题已经解决；它只是把 Deferred 默认截图基线正式落档，并把 Forward baseline 阻塞点缩小到可针对性修复的范围。
- 2026-07-16：Phase 0 补上了一个真正可复用的 SSAO / bloom / postprocess / tone-mapping automation smoke 入口，而不是继续依赖开发者本地 `Editor.json`。`AppAutomation` 现在会从 automation config 读取 `smoke.deferred.ssao.enabled`、`smoke.postprocess.enabled`、`smoke.postprocess.bloom.enabled`、`smoke.postprocess.toneMapping.enabled` 与 `smoke.postprocess.toneMapping.curve`，并在 runtime/pipeline 初始化后把这些 override 应用到 Forward / Deferred 的 `PostProcessingStage` 以及 Deferred 的 SSAO 开关；对应的配置解析也补进了 `AppAutomationConfigTest`。这让 `todo.md` 里那条“建立 SSAO、bloom、postprocess、ACES 冒烟入口”终于不再只是口头要求，而是有了版本化 config 和可重复命令入口。
- 直接收益：这一步优先补的是后续验证效率，而不是再在 Deferred/Forward 主链边上做一刀低复用的小清理。以后只要碰 SSAO、bloom、tone mapping curve、postprocess output 或 editor screenshot 链，就可以复用同一份 automation config 和固定相机/帧号去做低噪音回归，而不用手改本机 editor 配置再担心忘记还原。
- 当前停止线：这次没有顺手扩成“把所有 smoke 场景都统一重写成一套 automation DSL”。当前只补齐了 `todo.md` 明确缺失的 SSAO / postprocess 这组入口，并把版本化 config 落在 `.agents/plan/render-resource-and-graph-refactor/postprocess-smoke.automation.json`；Forward 默认截图基线和 screenshot 对比产物仍然按 `todo.md` 保持未完成。
- 2026-07-16：Forward 的 shadow 录制也开始并进主 viewport graph shell。此前虽然 shadow 子系统内部已经具备 `appendGraphPasses()`，但 `ForwardRenderPipeline` 仍然在每帧先调用 `_shadowStage->execute(stageCtx)` 直接录制 shadow，再单独构建并执行 viewport graph；这意味着 Forward 主帧在运行时语义上仍是一半 graph、一半 direct execute。现在 Forward 会先对 shadow stage 做 `applySettings() + prepare()`，然后在构建 viewport graph 时把 shadow graph pass 一并 append 进去，并让 `"Forward Viewport"` pass 显式 `dependsOn(shadowPass)`。这样 Forward 主帧的 shadow -> viewport 顺序终于回到同一张 graph/executor 里表达，而不是继续靠外层手工调度顺序串起来。
- 直接收益：这一步不是把 shadow 技术内部彻底重写，而是把已经存在的 graph 化能力真正接回 Forward 主循环。它让 Forward 又少掉了一段 graph 外主路径录制壳，也让 shadow 与 viewport 的依赖顺序开始服从同一套 compiled order / imported resource / executor 生命周期语义。
- 当前停止线：这并不声称 Forward 已经像 Deferred 一样形成单个覆盖全帧的统一 graph。postprocess 这条链当前仍是 viewport graph 之后的独立 `PostProcessingStage::execute()` 调用；这轮先把已经具备 `appendGraphPasses()` 的 shadow 接回主 graph，避免 scope 继续膨胀成“顺手把整个 Forward 全帧 graph 一次做完”。
- 2026-07-16：graph raster rendering helper 已补上 color resolve attachment 表达能力，Forward viewport 因而可以把上一轮留下的 `MSAA/resolve` fallback 一并收回 graph。此前 `RGRenderContext::ColorAttachmentRenderingDesc` 只能表达单个 color target，导致 Forward 即便已经把非-MSAA 主路径收进 graph，一旦走 resolve attachment 就仍要退回 pipeline 层手工 `RenderAttachmentSet + begin/endRendering`。现在 graph color attachment desc 已能显式携带 `resolve` handle 与 `resolveMode`，helper 会在运行时解析并保活 resolve `RenderImage`，再把 `resolveImage/resolveImageView/resolveMode` 写回底层 `RenderAttachment`；对应 core test 也新增了 `RenderGraphCoreTest.RasterRenderingHelperSupportsResolveAttachment` 来覆盖这条 helper 语义。
- 直接收益：这一步补的是 graph attachment model 自身的一块真实能力缺口，而不是只为 Forward 写特殊分支。Forward viewport 现在不再因为 resolve attachment 而保留第二套 pipeline-level rendering scope；后续如果别的 runtime/offscreen pass 也要把 MSAA color + resolve 收进 graph，可以直接复用同一套 helper 与状态计划语义。
- 当前停止线：这并不声称仓库里已经全面启用 MSAA viewport 主链；当前代码现实仍是 `bMSAA == false`、viewport spec 默认 `Sample_1`。这次做的是把“只要进入 resolve attachment 路径，就必须退回手工 beginRendering”的结构性缺口先补掉，使 graph 壳本身不再受这个限制。
- 2026-07-16：Forward 主 viewport 的外层 rendering scope 已开始收进 graph-backed shell。此前 `ForwardRenderPipeline::executeViewportPass()` 自己直接在 runtime/pipeline 层拼 `RenderAttachmentSet`、调用 `beginRendering()`/`endRendering()`，然后再把 lit/unlit/aux stage 与 viewport overlay 塞进这个手工 scope；这正好落在 `Phase 12` 明确要清掉的那类“Runtime/App 的非 executor/pass-internal 代码直接操作 rendering scope”的遗留边界上。现在在当前真实主路径下（`bMSAA == false`、viewport spec 仍是 `Sample_1`），Forward 会改为把 color/depth attachment 作为 imported graph texture 导入持久 `RenderGraphExecutor`，由单个 `"Forward Viewport"` graph pass 负责开启 raster rendering、执行 `_viewportStage`、录制 viewport overlay 并结束 rendering；pipeline 层只保留对 graph 的构建与执行壳，不再在这条主路径里直接 `beginRendering()`。
- 直接收益：这一步不是把 Forward 整条管线都 graph 化，而是先精准收掉最典型的一段主路径 legacy 壳，和 Deferred 之前对 GBuffer / overlay / postprocess 做的 graph-shell 收口方向对齐。Forward 当前真实主 viewport 录制终于开始服从同一套 imported resource + executor + rendering helper 语义，而不是继续在 pipeline 层手拼 attachment scope。
- 当前停止线：MSAA/resolve 这条 fallback 这轮仍保留旧路径。原因不是回避难点，而是当前仓库里的 Forward viewport 主路径现实上仍是 `Sample_1`、`bMSAA == false`，而 graph 的 raster desc 目前还没有显式表达 resolve attachment；因此这次先把真实主链收进 graph，并把 resolve/MSAA 明确留作下一刀接口补口，而不是把 scope 膨胀成“先重做 graph attachment API 再谈 Forward 主路径”。
- 2026-07-16：`AppLifecycle` 里又收掉了一组同一调用链上的重复 `waitIdle()`。此前 `quit()` 入口会先全局等待一次，随后 `unloadScene()` 又会再次等待，而 `RenderRuntime::shutdownRuntimeServices()` 里在真正销毁 runtime service 前还会再等一次；这让退出路径上同一批未完成 GPU 工作被连续等待了多次。`loadScene()` 也有类似重复：当它先通过 `stopRuntime()` 或 `stopSimulation()` 切回 editor 时，这两个模式切换函数已经先做过一次 render idle，紧接着 `loadScene()` 自己又无条件再等一次，然后才交给 `SceneManager::loadScene()`。
- 直接收益：这一步没有动 scene unload、runtime shutdown 或 play-mode exit 本身真正需要的生命周期边界，而是把“同一条退出/切场景链路里重复等待同一批 GPU 工作”的冗余层次削掉。现在 quit 仍然会在 unload scene 与 runtime shutdown 的真实边界等待；runtime/simulation -> loadScene 也仍然先经过 play-mode exit 的等待，只是不再立刻重复等第二次。
- 当前停止线：`unloadScene()`、`stopRuntime()`、`stopSimulation()` 和 `RenderRuntime::shutdownRuntimeServices()` 里的 `waitIdle()` 这轮继续保留；它们分别对应 scene teardown、play-mode exit 和 runtime service shutdown 这些仍有真实 owner/lifetime 切换的边界，不在“重复等待”清理范围内。
- 2026-07-16：startup / pipeline init 路径里又清掉了一组冗余 `waitIdle()`。代码审计确认 `RenderRuntime::initFrameServices()` 里的 ImGui 初始化只做 backend/context 初始化，并不会在这里提交一次性 GPU 命令；`ForwardRenderPipeline::init()` / `DeferredRenderPipeline::init()` 自己也只是在组装 viewport/postprocess/shadow/stage 资源，不承担 frame submit。与此同时，pipeline switch 路径本来就在 `RenderRuntime::applyPendingRenderPipelineSwitch()` 外层先做了一次全局 `waitIdle()`，Forward 的 shadow refresh 也早已在 `applyPendingResourceRefreshes()` 外层等待后才进入 `initShadowResources()`。这些内层 init `waitIdle()` 因此既没有新的同步对象可等，也只是把启动/切管线路径重新拉回“层层全局 idle”的保守模式。
- 直接收益：这一步继续把同步语义往真正的 owner 切换边界上收，而不是让每个 init helper 都顺手做一次 device idle。现在 startup、pipeline init 和 shadow refresh 这几条路径更明确地依赖外层已存在的生命周期边界：启动期尚未 submit、pipeline switch 已先全局等待、shadow refresh 已先等待后销毁/重建。
- 当前停止线：pipeline switch、shutdown、显式 shadow/resource rebuild 入口上的外层 `waitIdle()` 仍然保留；它们现在仍承担真实的 owner 切换与全局生命周期保护，不在这次“初始化期冗余同步”清理范围内。
- 2026-07-16：`RenderRuntime::beginFrameCommandBuffer()` 里的每帧全局 `waitIdle()` 已删除。此前 runtime 在进入 `_render->begin()` 前，会先对整台 device 做一次全局 idle；而 Vulkan 后端自己的 `VulkanRender::begin()` 实际已经在当前 frame slot 上执行 `vkWaitForFences(frameFences[currentFrameIdx])`，随后才 `DeferredDeletionQueue::flush(App::_frameIndex)`、处理 swapchain dirty recreate 与 acquire。也就是说，frame-boundary 上真正需要的同步早已收敛在后端 `begin()` 里，runtime 侧这次全局 idle 只是把主路径重新拉回到“每帧整机停顿”的保守模式。
- 直接收益：这一步没有假装“已经彻底去掉所有 `waitIdle()`”，但它确实去掉了 Vulkan 主渲染热路径上一处最重、且会掩盖 lifetime/replacement 问题的全局同步。后续继续验证 imported keepalive refresh、registry replacement 与 deferred deletion 时，frame start 的行为终于更接近真实目标：依赖 per-flight fence 和 frame-boundary retirement，而不是靠每帧 device idle 兜底。
- 当前停止线：pipeline switch、shutdown、显式资源重建等路径上的 `waitIdle()` 仍然保留；这些调用各自涉及 owner 切换、全局 backend 生命周期或 legacy Forward/Deferred refresh 边界，不能和这次热路径清理混为一谈。本次只收口 `RenderRuntime -> begin()` 之间那次已经被后端 fence 等待覆盖的冗余同步。
- 2026-07-16：`RenderRuntime` 启动链里还有一处真实的 startup 一致性缺口也已修掉：`initDiagnostics(appDesc)` 之前放在 `initRenderBackend(appDesc)` 前面，导致 `RenderDiagnosticsService::init()` 首次执行时拿到的 `_render` 仍是空指针。这样 `configureRenderContext()` 会直接早退，连 swapchain recreate listener 也不会挂上去；如果打开 RenderDoc，capture 集成的首次上下文绑定会落空。现在初始化顺序已调整为先创建 render backend，再初始化 diagnostics，使 RenderDoc context 与 swapchain recreate 回调从第一次 init 起就绑定在真实 backend 上。
- 直接收益：这一步补的是 runtime startup/shutdown 一致性里一块真实的初始化顺序问题，而不是单纯挪调用位置。它让 diagnostics/RenderDoc 这类 graph 外外围能力，不再成为“backend 已有，但服务仍以 null backend 完成 init”的特殊例外。
- 2026-07-16：`RenderGraphResourceRegistry` 的 imported keepalive refresh 也开始对齐延迟退休语义。此前 imported texture / buffer 在“handle 不变、image/view/buffer 也不需要 replacement，但 retained keepalive 集合发生变化”时，会直接覆盖旧的 retained owner；这意味着旧 keepalive 的释放没有走 `DeferredDeletionQueue`，只是在当前 runtime 因为每帧 `waitIdle()` 而暂时没暴露成明显问题。现在 texture/buffer 这两条 refresh 路径都会先把旧 retained 集合移交给 `retireRetainedResources()`，再接上新的 retained 集合，使 imported keepalive refresh、replacement、prune 和 clear 四种出口终于统一到同一套 deferred-retirement 语义。
- 直接收益：这一步补齐的是 `graph registry replacement / keepalive refresh / deferred deletion` 之间一块真实的不一致，而不是又一层接口整理。后续如果继续推进“减少每帧 `waitIdle()` 依赖”或压实 submit-time lifetime，imported 资源在 refresh-but-no-replacement 情况下不再是一个语义特例。
- 验证结果：
  - 新增/收紧 `RenderGraphCoreTest.ResourceRegistryRefreshesImportedKeepAliveWithoutRecreatingView`
  - 新增/收紧 `RenderGraphCoreTest.ResourceRegistryRefreshesImportedBufferKeepAliveWithoutReplacingBuffer`
  - 两个用例现在都明确要求：refresh 后旧 keepalive 仍存活，直到 `DeferredDeletionQueue::flushAll()` 才释放
- 2026-07-16：`Phase 10 / 删除剩余 compatibility adapter` 又做了一轮代码审计，结论是这项已经到自然停止线，不再继续扩成 source/result state 拆分实现。额外证据包括：
  - `SkyboxRuntimeState::cubemapTexture` 仍直接承载 cubemap-from-files source；`sourcePreviewTexture` 仍是 cylindrical source 的 editor/debug 预览输入，不是 preprocess result 的兼容缓存。
  - `EnvironmentLightingRuntimeState::cubemapTexture` 仍直接承载本地 cubemap asset source；当 source 来自 `SceneSkybox` 时，真正的 source 解析已经通过 `resolveEnvironmentSourceCubemap()` 回到 scene skybox state，而不是再在 environment state 内复制一份本地真相。
  - 对外 query/preview 面现在已经基本按语义分层：`EnvironmentLightingSceneResources` 用 `ImageResourceRef` 暴露渲染可消费资源，preview 面直接给 `RenderImage/IImage/IImageView`，provider 边界只在 fallback/descriptor 最后一跳继续容纳 texture 语义。
  - 这轮同时删除了一个已经没有任何调用点的 compat 死 helper：`detail::wrapRenderImageAsTexture()`。它曾经代表“把 owner-backed result 再包回 `Texture`”的旧适配方向；现在定义与声明都已去掉，说明这一层至少在 `ResourceResolveSystem` 内部已经不再有真实消费者。
- 直接收益：`Phase 10` 的两个调查项现在都已经有代码支持的结论，后续不会再在 environment/skybox 这条线上反复犹豫“是不是还该继续清 texture 字段”。这让下一步可以更专注地回到真正推进主路径的切口，而不是继续做表层 compat 清扫。
- 当前停止线：这并不声称整个仓库已经完全没有 texture-facing 边界；fallback texture、descriptor 最后一跳、以及 preprocess pipeline 内部局部 `Texture::wrap(faceView)` 这种局部使用仍然存在。但这些要么是明确的 source/fallback 语义，要么是更底层的 pipeline 内部局部实现，不再属于 `Phase 10 / 删除剩余 compatibility adapter` 这项的高价值清理范围。
- 对应计划：
  - `todo.md`：`Phase 10 -> 删除剩余 compatibility adapter`
  - `plan.md`：`Phase 10 -> 外围 GPU 工作流迁移`
- 2026-07-16：`Phase 10 / 评估 environment preprocess 使用独立 graph 还是 shared executor` 已完成一轮代码核查。当前结论是：environment preprocess 继续保留独立 offscreen scheduler 更符合现有执行模型，不并入 Deferred/Postprocess/BRDF LUT 那类 caller-owned shared `RenderGraphExecutor`。
- 代码依据：
  - `AppFrameLoop::tickRender()` 会在主渲染提取前先调用 `renderRuntime->getOffscreenTaskService().tick(app)`；`OffscreenTaskService` 自己持有独立 command buffer、独立 fence，并在每帧先等待上一次 offscreen submit 完成，再录制/提交本帧队列中的 offscreen job。
  - `ResourceResolveSystem` 的 skybox/environment source、irradiance、prefilter 分支都只是在状态机里创建 `OffscreenJobState`，并在 `Pending` 阶段通过 `detail::tryQueueJob()` 交给 `OffscreenJobRunner`；真正 GPU 完成、失败与结果接管都按 job phase 跨帧回收，不是调用点同步 `prepare/execute` 一次 graph 就立刻得到结果。
  - 三条 preprocess pipeline `EquidistantCylindrical2CubeMap`、`CubeMap2PBRIrradianceMap`、`CubeMap2PBRPrefilteredEnv` 当前仍直接面向 `ICommandBuffer` 录制：它们自己创建 transient descriptor pool / subresource view，手工做 `transitionImageLayoutAuto()`，并直接 `beginRendering()/endRendering()`；文件虽 include 了 `RenderGraphExecutor`，但当前执行路径并没有真正构图并走 executor。
  - 对比之下，`DeferredRenderPipeline`、`PostProcessingStage`、`PBRGenerateBrdfLUT` 的 shared executor 都是调用点同步构建 graph、立即 `prepare/execute`、随后直接从 executor registry 解析结果；它们不承担 offscreen job queue、独立 fence 和跨帧 phase 跟踪。
- 直接收益：这次把 `Phase 10` 里“评估 environment preprocess 使用独立 graph 还是 shared executor”从开放问题收成了有代码依据的结论，后面不会再为了“是不是应该统一成 shared executor”反复绕回调度层。现在更合理的下一步，是继续判断 source/result state 是否还值得再拆，或只在 job 内部逐步收敛 dedicated graph execute，而不是把 offscreen scheduler 的 owner/submit 边界和主渲染 executor 混成一层。
- 当前停止线：这不是说 environment preprocess 永远不能 graph 化；只是当前最合理的 graph 化粒度是“保留 graph 外 offscreen scheduler，再看单个 job 内部是否值得 dedicated graph execute”，而不是现在就把 `OffscreenTaskService`、job queue 和 Deferred/Postprocess 的 shared executor 合并成同一种运行时语义。
- 对应计划：
  - `todo.md`：`Phase 10 -> 评估 environment preprocess 使用独立 graph 还是 shared executor`
  - `plan.md`：`Phase 10 -> 外围 GPU 工作流迁移`
- 2026-07-16：`Phase 10 / 删除剩余 compatibility adapter` 继续往 scene-skybox 依赖路径里收了一层重复缓存：当 environment source 使用 `SceneSkybox` 时，environment runtime state 不再把 skybox 的 cubemap owner/texture 再复制进自己的 `cubemapRenderImage/cubemapTexture` 作为一份本地真相，而是直接把 scene skybox 当作 source dependency 来消费。derived preprocess dirty 分支现在会按 `usesSceneSkybox()` 直接解析 source resource；preview 查询也会在这个路径下直接回到 scene skybox 的 preview/image/view，而不是先要求 environment state 里再维护一份镜像缓存。
- 直接收益：这一步删掉的是 `SceneSkybox -> EnvironmentLighting` 之间一块真正的重复 owner/compat cache，而不是改字段名字。现在 environment 在依赖 scene skybox 时，不再同时维护“scene skybox 真相 + environment 本地拷贝真相”两份 source cubemap 语义；这让剩下的 `cubemapTexture` 更清楚地收敛到本地 cubemap asset source 这类真实 source 场景。
- 当前停止线：这一步没有删除 `cubemapTexture` 本身，因为 cubemap asset source 和本地 cubemap-from-files 这类路径仍真实需要 texture 语义；它删掉的是 scene skybox 依赖路径下的重复缓存，而不是把所有 source cubemap 表达统一硬改成单类型。
- 对应计划：
  - `todo.md`：`Phase 10 -> 删除剩余 compatibility adapter`
  - `plan.md`：`Phase 10 -> 删除剩余 compatibility adapter`
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/drop-scene-skybox-env-duplication.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=warn --log-detail-level=error"`：进程正常退出，输出文件 `/tmp/drop-scene-skybox-env-duplication.png` 已生成
- 2026-07-16：`Phase 10 / 删除剩余 compatibility adapter` 又删掉了一块已经变成纯残留的 runtime-state compat surface：`EnvironmentLightingRuntimeState::irradianceTexture` 和 `prefilterTexture` 已经不再承担真实数据来源，它们既没有新的赋值路径，也不会在 derived preprocess 完成后继续作为 owner 真相存在；现在这两个字段及其对应的判空、retire、preview/view rebuild fallback 都已经移除，irradiance / prefilter 的 runtime state 明确只以 owner-backed `RenderImage` 作为结果真相。
- 直接收益：这一步不是 helper 整理，而是把 environment derived outputs 在 runtime state 里的双轨表达进一步缩成单轨 owner 真相。结合前一刀 owner-first preprocess 输入，这条链从 source ready -> queue derived preprocess -> derived result ready，已经不再需要靠 `irradianceTexture/prefilterTexture` 这类 state-level compat 字段来兜底。
- 当前停止线：这一步没有删除 `cubemapTexture`，因为 environment source 仍然需要覆盖 cubemap asset source 与 scene skybox texture source 两类真实 texture 语义；当前删除的是已经失去赋值与消费必要性的 derived-output compat 字段，而不是把所有 environment runtime texture 成员一刀切掉。
- 对应计划：
  - `todo.md`：`Phase 10 -> 删除剩余 compatibility adapter`
  - `plan.md`：`Phase 10 -> 删除剩余 compatibility adapter`
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/remove-env-derived-compat-textures.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=warn --log-detail-level=error"`：进程正常退出，输出文件 `/tmp/remove-env-derived-compat-textures.png` 已生成
- 2026-07-16：`Phase 10 / 删除剩余 compatibility adapter` 继续往 environment preprocess 内部推进了一刀：irradiance / prefilter job 的输入不再把 `state.cubemapTexture` 当成默认主入口，而是统一走 image-backed `ImageResourceRef`。这意味着 source cubemap 一旦已经 owner-backed 落成 `RenderImage`，后续 derived preprocess job 会优先沿 owner 语义继续消费；只有确实来自 texture 资产语义的路径，才通过同一个 resource ref 落到 texture fallback。这样 preprocess 内部不再要求调用方自己拆开 `renderImage + texture` 再传两套参数，而是让 job 边界直接接受统一资源语义。
- 直接收益：这一步删掉的是 environment derived preprocess 这条链内部还残留的一块 compat-style 输入 contract，而不是只改 scene query 或 descriptor consumer。现在从 source cubemap ready 到 irradiance / prefilter queue 之间，owner-first 语义终于能继续往下传，不需要先判断“这里是不是必须从 `cubemapTexture` 进入 job”。
- 当前停止线：这一步没有删除 `EnvironmentLightingRuntimeState` / `SkyboxRuntimeState` 里仍保留的 texture 成员，因为它们对 cubemap asset source、source preview 和某些 pending 状态仍有真实语义；它只把 derived preprocess job 的输入 contract 从 texture-first 收紧成统一 image-backed resource。
- 对应计划：
  - `todo.md`：`Phase 10 -> 删除剩余 compatibility adapter`
  - `plan.md`：`Phase 10 -> 删除剩余 compatibility adapter`
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/owner-first-env-preprocess-input.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=warn --log-detail-level=error"`：进程正常退出，输出文件 `/tmp/owner-first-env-preprocess-input.png` 已生成
- 2026-07-16：`Phase 10 / 删除剩余 compatibility adapter` 又继续往 scene query contract 里收了一层：resolver / provider / Deferred graph import 之间关于 skybox / environment cubemap、irradiance、prefilter 的传递，不再使用并行的 `renderImage + texture` 裸字段约定，而是统一收成一份 image-backed resource contract。新的 `ImageResourceRef` 明确表达“这是一份渲染可消费的 image 资源，背后可以是 owner-backed `RenderImage`，也可以是资产语义的 `Texture`”；provider 直接取 view 写 descriptor，Deferred graph import 则通过新的 import helper 重载继续保住 retained resource 语义，不再让每一层 consumer 自己重复分辨两套字段。
- 直接收益：这一步删掉的是 resolver -> provider -> Deferred 之间还残留的一整块 compatibility-style query surface，而不是再做一层局部 helper。现在同一类 scene lighting 资源跨 query / descriptor / graph import 的主语义已经统一成“image-backed resource”，后面继续评估还剩哪些 compat adapter 时，不需要再反复处理 skybox/environment 这条链上的平行字段 contract。
- 当前停止线：这一步没有删除 runtime state 内部仍保留的 `Texture` 成员——那些对 cubemap asset source、cylindrical source preview 或 offscreen job 输入仍然有真实语义；它删掉的是 scene query 和 render consumer 边界上的 compat contract，而不是强行把所有 environment/s​​kybox 运行时状态一次性全改成单类型。
- 对应计划：
  - `todo.md`：`Phase 10 -> 删除剩余 compatibility adapter`
  - `plan.md`：`Phase 10 -> 删除剩余 compatibility adapter`
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/unify-scene-image-resource-contract.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=warn --log-detail-level=error"`：进程正常退出，输出文件 `/tmp/unify-scene-image-resource-contract.png` 已生成
- 2026-07-16：`Phase 10 / 删除剩余 compatibility adapter` 又往 provider 边界里收了一层：scene skybox / environment lighting descriptor set 更新不再为了 `RenderImage` 结果额外维护 `sceneCompatTexture` 这类 provider-side compat wrapper cache，而是直接按 owner-first 语义取 `IImageView` 写 descriptor。现在 provider 对 scene cubemap / irradiance / prefilter / BRDF LUT 的消费已经是“能直接拿 view 就直接拿 view；天然 asset texture 仍走 texture 自带 view”，不再把 owner-backed 输出再包回一层运行时 `Texture`。
- 直接收益：这一步删掉的是一整块真实在运行时参与状态缓存和 descriptor 更新的 compat adapter，而不是只改 API 外形。后续继续收 resolver -> provider scene query contract 时，provider 自己已经不用再背着 `sceneCompatTexture` / `scene*CompatTexture` 这些 wrapper cache 继续存在。
- 当前停止线：这一步没有删除 resolver 查询里仍然同时返回 `RenderImage` / `Texture` 的 scene resource contract，也没有动材质/descriptor 协议天然仍以 `Texture` 资产为输入的路径；因此它依然属于 `Phase 10` 的 adapter 删除，而不是 environment/skybox 查询模型的最终收口。
- 对应计划：
  - `todo.md`：`Phase 10 -> 删除剩余 compatibility adapter`
  - `plan.md`：`Phase 10 -> 删除剩余 compatibility adapter`
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/remove-provider-compat-wrappers.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=warn --log-detail-level=error"`：进程正常退出，输出文件 `/tmp/remove-provider-compat-wrappers.png` 已生成
- 2026-07-16：`Phase 10 / 删除剩余 compatibility adapter` 继续收掉了一层对外 compat contract：`ResourceResolveSystem` 的 skybox / environment preview API 不再把 preprocess 结果作为 `Texture*` 暴露给 editor debug consumer，而是改为直接导出 shared `IImage` + face/mip preview views。这样 debug / preview 观察面不再把 owner-backed preprocess 输出重新包装成“预览也必须先拿 compat texture”的旧协议；真正还需要 `Texture` 的 compat wrapper 继续只保留在 descriptor/provider 边界和 cylindrical source preview 这类天然 texture 语义的路径。
- 直接收益：`Phase 10` 里“删除剩余 compatibility adapter”这项又少掉了一块明确的 consumer contract，而不是只在内部 state 上做准备。后续继续清 scene/resource query、provider snapshot 或 environment preprocess graph 归属时，不需要再把 editor preview 这条链也当成 `Texture*` 兼容面一起背着走。
- 当前停止线：这一步没有删除 `findSceneSkyboxTextureShared()`、`EnvironmentLightingSceneResources` 这类仍服务于 scene/provider/descriptor 消费的 texture-facing 查询，也没有改 cubemap asset source 或 source preview 天然以 `Texture` 表达的路径；因此它仍然是 `Phase 10` 的一刀 adapter 删除，不是把 environment/skybox 全链 API 一次性翻掉。
- 对应计划：
  - `todo.md`：`Phase 10 -> 删除剩余 compatibility adapter`
  - `plan.md`：`Phase 10 -> 删除剩余 compatibility adapter`
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/preview-image-view-contract.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=warn --log-detail-level=error"`：进程正常退出，输出文件 `/tmp/preview-image-view-contract.png` 已生成
- 2026-07-16：`Phase 10 / 删除剩余 compatibility adapter` 这条继续往前推进了一步：owner-backed preprocess 输出已经不再通过 `ResourceResolveSystem` 的 scene/resource query 对外再携带一份 state-level compat `Texture` 真相。上一批已经先把 skybox/environment preprocess 结果从 runtime state 的长期 compat cache 里拿掉；这一步进一步让相关完成态和对外查询都更明确地站在 owner-first 语义上：对于 cylindrical preprocess、environment cubemap、irradiance、prefilter 这几类 offscreen 结果，resolver 主体只保留 `RenderImage` owner + preview views，compat wrapper 继续只留在真正需要 `Texture` 的 provider / descriptor 边界按需生成。
- 直接收益：`Phase 10` 里“删除剩余 compatibility adapter”不再只是内部准备工作，而是已经把 preprocess 结果对外暴露语义进一步收紧成 owner-first。后续无论是继续评估 environment preprocess 属于独立 graph 还是 shared executor，还是继续清理剩余 compat surface，这条 offscreen 输出链都更接近统一资源/状态模型。
- 当前停止线：这一步没有去动 cubemap asset source 本身天然以 `Texture` 表达的路径，也没有改 editor preview / descriptor 最终可能仍通过 compat wrapper 取 view 的事实；它只收紧了 preprocess 结果在 resolver/query 边界上的 compat 暴露，因此仍然属于 `Phase 10` 的 adapter 删除，而不是把 environment/skybox 的所有 API 一次性重写。
- 对应计划：
  - `todo.md`：`Phase 10 -> 删除剩余 compatibility adapter`
  - `plan.md`：`Phase 10 -> 删除剩余 compatibility adapter`
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/remove-preprocess-state-compat-cache.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=warn --log-detail-level=error"`：进程正常退出，输出文件 `/tmp/remove-preprocess-state-compat-cache.png` 已生成
- 2026-07-16：`Phase 10 / 删除剩余 compatibility adapter` 这条又往前挪了一刀：owner-backed preprocess 输出已经不再在 `ResourceResolveSystem` runtime state 里长期缓存 compat `Texture`。此前 skybox cylindrical preprocess、environment cubemap、irradiance、prefilter 这些 offscreen job 一旦完成，resolver 都会立刻把产出的 `RenderImage` 再 `wrapRenderImageAsTexture()` 回写进 `cubemapTexture/irradianceTexture/prefilterTexture`，让 runtime state 同时维护 owner 真相和一份 state-level compat cache。现在对于这些 preprocess 产物，resolver 只保留 `RenderImage` owner 与 preview views；旧的 compat texture 若存在则立即退休，descriptor 侧需要的 compat wrapper 继续只在 provider 边界按需生成。
- 直接收益：这一步不只是“允许 owner-ready completion”，而是进一步把 `Phase 10` 要删除的 compatibility adapter 从 runtime state 真相里实质性拿掉一部分。后续继续评估 environment preprocess 是独立 graph 还是 shared executor 时，offscreen 结果进入 state 的语义会更接近统一资源/状态模型，而不是先落成 owner 再立刻回写一份 compat texture 缓存。
- 当前停止线：这一步没有删除 cubemap-from-files 这类资产语义路径天然持有的 `Texture`，也没有改 editor preview / descriptor consumer 最终仍可能通过 compat wrapper 取 `IImageView` 的事实；它只删除了 preprocess 结果在 resolver state 内的长期 compat cache，因此属于 `Phase 10` 的 adapter 收缩，不是 environment 全链类型重写。
- 对应计划：
  - `todo.md`：`Phase 10 -> 删除剩余 compatibility adapter`
  - `plan.md`：`Phase 10 -> 删除剩余 compatibility adapter`
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/remove-preprocess-state-compat-cache.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=warn --log-detail-level=error"`：进程正常退出，输出文件 `/tmp/remove-preprocess-state-compat-cache.png` 已生成
- 2026-07-16：skybox / environment preprocess 完成态也开始摆脱“必须先 wrap 成 compat `Texture` 才算成功”的旧门槛了。此前 cylindrical->cubemap、environment cubemap、irradiance、prefilter 这几条 offscreen job 即便已经拿到了合法的 `RenderImage` 输出，只要最后一步 `wrapRenderImageAsTexture()` 失败，就会把整条状态机直接打回 failed；同时 environment 复用 scene skybox 时，也只会把 `cubemapTexture` 当成唯一可同步来源。现在这些分支都会把 owner-backed `RenderImage` 视为 preprocess 完成的真实结果：wrap 只作为可选 compat 缓存保留；scene skybox -> environment source 同步也直接复制 skybox state 上的 owner+texture snapshot，而不是再把 `cubemapTexture` 当成唯一入口。
- 直接收益：runtime state 终于不再把 compat wrapper 失败等同于 preprocess 失败。这样 owner-first 主线从 offscreen job 输出进入 skybox/environment state 的这一步就更连续了；后续若继续清理 `cubemapTexture/irradianceTexture/prefilterTexture` 在 resolver state 里的长期真相地位，状态机本身已经先不再依赖 wrapper 成功与否。
- 当前停止线：这一步没有删除 runtime state 里的 compat texture 字段，也没有改 descriptor/material consumer 最终仍可能读取 `Texture` / `IImageView` 的事实；它只是把 preprocess 完成态与 scene-skybox 同步的判断改成 owner-first，因此仍属于 resolver runtime state 收口，而不是 environment 全链类型重写。
- 验证结果：
  - `make b t=HelloMaterial` 通过
- 2026-07-16：scene skybox / environment descriptor 这层最后的 `Texture` compat 需求，也开始从 `ResourceResolveSystem` 运行时状态往 `RenderSharedResourceProvider` 边界收口了。此前 provider 在更新 scene skybox descriptor 与 environment lighting descriptor 时，仍把 `Texture*` 当成唯一可信输入；即便 resolver snapshot 已经同时带出 `cubemap/irradiance/prefilter` 的 `RenderImage` owner，provider 也会先把“缺 texture 但 owner 已就绪”的情况直接判成 fallback，导致 runtime state 这边很难继续向 owner-first 推进。现在 provider 会在真正写 descriptor 的最后一跳，按需把 owner-backed `RenderImage` 临时包成 compat `Texture`，并缓存这层 wrapper 只服务 descriptor update；同时 scene environment snapshot 的完成判断也改为 owner/texture 二者择一，不再只盯 `Texture*`。
- 直接收益：`Texture::wrap()` 这层 compat 语义终于更接近“descriptor 边界的最后一跳适配”，而不是继续绑在 `ResourceResolveSystem` runtime state 的长期真相上。后续如果继续削 environment / skybox state 里的 compat texture、放宽 preprocess 完成态对 wrapper 的依赖，这一层 provider 已经先接住 owner-backed 输入，不需要再把 descriptor consumer 当成阻碍。
- 当前停止线：这一步没有删除 resolver state 里的 `cubemapTexture/irradianceTexture/prefilterTexture`，也没有改材质/descriptor 协议最终仍以 `Texture` / `IImageView` 写入的事实；它只是把 scene skybox 与 environment lighting descriptor 的 compat 生成时机推迟到 provider 边界，因此仍属于 runtime consumer 边界收口，而不是 environment 全链类型重写。
- 验证结果：
  - `make b t=HelloMaterial` 通过
- 2026-07-16：environment derived preprocess 这条输入边界也开始支持 owner-first 了。此前 `CubeMap2PBRIrradianceMap` / `CubeMap2PBRPrefilteredEnv` 和 `ResourceResolveSystem` 的 offscreen job 仍把 `Texture*` 当成唯一有效的 cubemap 输入契约；即便 runtime state 里已经有 `cubemapRenderImage` owner，irradiance/prefilter 这两条派生 job 也必须先等 compat texture 就位，才能继续执行与写 descriptor。现在两个 pipeline 的 execute context 都改为同时接受 `RenderImage* inputImage` 和 `Texture* inputTexture`，执行时优先从 owner 取 image/view，只在兼容路径上回退到 texture；`ResourceResolveSystem` 也同步允许基于 `cubemapRenderImage` 启动 irradiance/prefilter job，并用 owner 的尺寸/format 生成输出 cubemap。
- 直接收益：environment preprocess 这条“cubemap -> irradiance/prefilter” 的真实运行路径，不再被旧的 `Texture*` 单一输入边界卡住。后续继续压 Deferred/environment replacement、shutdown 与 deferred deletion 一致性时，这两条派生 job 已经能直接跟随 runtime state 里的 owner 真相推进，而不是每次都先补一层 compat texture 才能开工。
- 当前停止线：这一步没有删除 `EnvironmentLightingRuntimeState` 里的 compat texture，也没有改 environment descriptor set、材质采样或最终资产语义对象仍依赖 `Texture` 的事实；它只把 derived preprocess 的输入边界放宽为 owner-first，因此仍属于 environment runtime / offscreen job 边界收口，不是 environment 全链类型重写。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/environment-derived-owner-first.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=warn --log-detail-level=error"`：进程正常退出，输出文件 `/tmp/environment-derived-owner-first.png` 已生成
- 2026-07-16：scene environment 这条 owner-first 查询也开始从分散 helper 收成单一 snapshot 了。此前 `RenderSharedResourceProvider::resolveSceneEnvironmentLightingTextures()` 每次都要分别向 `ResourceResolveSystem` 取 cubemap / irradiance / prefilter 的 render-image 与 texture 六个 scene query；这些 helper 内部各自再重复遍历 scene/environment state、重复处理 `usesSceneSkybox()` fallback，provider 再把它们二次组装成 `EnvironmentLightingTextureSet`。现在 `ResourceResolveSystem` 直接提供一份 `EnvironmentLightingSceneResources` snapshot，把 scene skybox fallback、ready-state 判定与 cubemap/irradiance/prefilter owner truth 一次性收好；provider 只负责在此基础上补 fallback texture 与 BRDF LUT。
- 直接收益：Deferred / environment 这条链在 resolver -> provider 边界少了一层“同一个 scene state 被拆成六个 query 再重新拼回去”的分叉。后续继续压 replacement / shutdown / deferred deletion 一致性时，scene environment 资源选择逻辑会更集中，不容易再出现 owner / texture fallback 在不同 helper 里各自漂移。
- 当前停止线：这一步没有改 Deferred light pass 的 graph import 协议，也没有删除 environment descriptor set 最终仍需 `Texture` / `ImageView` 的事实；它只是把 scene environment 资源查询收口成单一 owner-first snapshot，属于 provider/resolver 边界的整理，而不是 environment 全链类型重写。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/environment-scene-resource-snapshot.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=warn --log-detail-level=error"`：进程正常退出，输出文件 `/tmp/environment-scene-resource-snapshot.png` 已生成
- 2026-07-16：对 `todo.md` 里剩下的 `删除 Forward dirty render target refresh` 做了代码现实复核，结论是它当前还不是一个值得直接开做的独立小切片。`ForwardRenderPipeline` 里 `_pendingResourceRefreshMask` / `requestViewportResize()` / `applyPendingResourceRefreshes()` 仍真实驱动三类活跃路径：其一是 viewport resize 后通过 `_viewportRTSpec.extent -> recreateViewportResources()` 重建 attachment owner；其二是 RT Editor 的 `setRenderTargetColorFormat()` 触发 attachment format 变更，再向 `_viewportStage->refreshPipelineFormats()` 级联到 PBR/Phong/Unlit/Aux 多套 Forward pipeline；其三是 shadow 资源刷新时还会同步重建 depth image、descriptor 与 stage shadow state。也就是说，这条“dirty refresh” 现在仍是 Forward 非-graph 主链的真实 orchestration，而不是上一批那种已无 consumer 的 compat 外壳。
- 直接收益：这次调查避免了把一个仍在承担主链职责的运行时刷新协议，误当作低风险 dead code 清理去硬删。接下来排优先级时，Forward 这项应视为“需要伴随 Forward graph / resource replacement 编排一起收”的工作，而不是继续在当前 owner-aware 清理序列里零敲碎打。
- 当前停止线：这一步只更新了计划和优先级判断，没有改动 `ForwardRenderPipeline` 的刷新实现，也没有在本批里尝试拆掉 `_pendingResourceRefreshMask`、`waitIdle()` 或 stage format refresh；下一优先级因此仍回到 Deferred / environment replacement、shutdown 与 deferred deletion 一致性。
- 2026-07-16：Forward viewport 这组 legacy attachment adapter 也已经收掉了。此前 `ForwardViewportResources` 虽然主链早已以 `colorOwner/depthOwner/resolveOwner` 和对应 `RenderImage*` snapshot 驱动 viewport pass、postprocess 输入、editor/runtime debug 与 screenshot，但仍额外为每个 attachment 构造 `Texture::wrap()` compat 壳，并把 `color/depth/resolve` raw `Texture*` 一起挂在 snapshot 上。全仓复核后确认这组三份 compat texture 已没有任何真实 consumer；现在 `ForwardViewportResources` 只保留 attachment owner 与 raw `RenderImage*` snapshot，`buildForwardViewportResources()` 也不再为 color/depth/resolve 生成 compat wrapper。
- 直接收益：Forward viewport 终于和 Deferred 最近几批一样，把“当前帧 attachment 真相”进一步收口回 owner/image snapshot，而不是继续维护一套没人读的 `Texture` facade。这直接对应 `todo.md` 里的 `删除 ForwardViewport legacy attachment adapter`，后续继续推进 Forward graph 时，不需要再先判断这些 compat texture 是否还承担隐性 consumer。
- 当前停止线：这一步只删除确认无 consumer 的 Forward viewport compat attachment adapter，没有改 `ForwardRenderPipeline` 当前仍保留的 `waitIdle() + recreateViewportResources()` 刷新策略，也没有提前把 Forward pass 迁进 RenderGraph；因此它是一个 owner/adapter 清理批次，不是 Forward 主链迁移。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/remove-forward-viewport-legacy-adapter.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=warn --log-detail-level=error"`：进程正常退出，输出文件 `/tmp/remove-forward-viewport-legacy-adapter.png` 已生成
- 2026-07-16：Deferred viewport color 这条已经没有真实 consumer 的 compat texture 壳也已删除。此前 `_currentViewportResources.colorOwner` 早就是 runtime / editor / screenshot / debug output 真正使用的事实源，但 Deferred 仍额外保留 `_viewportTextureCompat`，并在 viewport snapshot 更新时继续构造 `DeferredViewportCompatColor`；全仓复核后，这个 compat texture 已只剩“创建 + reset”，没有任何真实调用面。现在 `_viewportTextureCompat`、对应的 `refreshViewportCompatTextures()`，以及仅为它服务的 `makeCompatTextureFromRenderImage()` helper 一起移除。
- 直接收益：Deferred viewport 主输出又少掉了一层已经空掉的 compat 外壳。后续继续审 Deferred viewport / postprocess / screenshot 边界时，不需要再分心判断这份 compat color texture 是否仍承担某个隐藏 consumer。
- 当前停止线：这一步只删除确认无 consumer 的 Deferred viewport color compat 壳，没有去动 Forward `ForwardViewportResources` 仍保留的 compat texture 结构，也没有扩大到 preview fallback、render-target editor 或 screenshot 接口重设计；因此它是 Deferred 专项 dead compat 清理，不是 viewport 兼容层全链改造。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/remove-deferred-viewport-color-compat.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=warn --log-detail-level=error"`：进程正常退出，输出文件 `/tmp/remove-deferred-viewport-color-compat.png` 已生成
- 2026-07-16：viewport depth debug 输出这条公共观察链现在也开始直接携带 shared owner，而不再通过 `Texture*` compat 暴露。此前 `IRenderPipelineDebugOutputs` / `RenderPipelineDebugOutputCatalog` 仍把 viewport depth 定义成 `Texture*`，Forward 从 `depthCompat`、Deferred 从 `_viewportDepthTextureCompat` 往外给 editor debug；这让主路径里已经存在的 `depthOwner` / `DeferredViewportResources.depthOwner` 在 debug export 边界又掉回了一次 compat texture。现在公共 debug 输出协议统一改成 `getViewportDepthImageShared()`，Forward / Deferred 都直接返回 depth owner，`RenderRuntimeEditorViewport` 也直接消费 `viewportDepthImageOwner`；同时 Deferred 那个只为旧 debug depth getter 服务的 `_viewportDepthTextureCompat` 已随之删除。
- 直接收益：viewport depth debug/export 终于和 viewport color、postprocess、bloom、SSAO、BRDF LUT 等前几批已经收过的链路站到同一份 owner 语义上。后续继续审 editor debug 观察面或 RenderRuntime debug catalog 时，不需要再把“depth 是唯一还靠 compat Texture 的视口输出”当作特例维护。
- 当前停止线：这一步只收了公共 debug 输出里的 viewport depth 边界，没有去改 `ForwardViewportResources` 仍保留的 color/depth/resolve compat texture 结构，也没有扩大到 editor preview fallback 或 render-target editor 其他协议；因此它是一个 debug/export owner-aware 收口，不是 viewport 资源模型全链重写。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/viewport-depth-owner-aware.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=warn --log-detail-level=error"`：进程正常退出，输出文件 `/tmp/viewport-depth-owner-aware.png` 已生成
- 2026-07-16：`RenderRuntime` 上一条已经没有真实 consumer 的 raw presentation getter 也已删除：`getPresentationImage()`。此前 runtime 对外已经同时提供了 `getPresentationImageShared()`，而 screenshot、editor/runtime 观察链与后续 presentation source 使用都已转向 shared owner；全仓复核后，确认 raw getter 只剩 declaration/definition，本身不再提供任何独立价值。
- 直接收益：presentation 这条当前帧输出链又少掉了一层“shared owner 已经是真相，但 runtime 还额外保留一个 raw 同义口”的旧出口。后续继续审 screenshot/presentation/export 边界时，不需要再维护一对 shared/raw presentation current-image getter。
- 当前停止线：这一步只删除确认无 consumer 的 runtime raw presentation getter，没有改 acquire/present graph 外 contract，也没有扩大到 editor viewport 或 screenshot request 的接口重设计；因此它是 dead contract 清理，而不是 presentation 生命周期逻辑改造。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/remove-dead-presentation-raw-getter.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=warn --log-detail-level=error"`：进程正常退出，输出文件 `/tmp/remove-dead-presentation-raw-getter.png` 已生成
- 2026-07-16：`BloomPostprocessing` 上三条已经没有真实 consumer 的 raw 输出 getter 也已删除：`getExtractImage()`、`getBlurImage()`、`getCompositeImage()`。前面几批已经把 bloom debug/export/runtime 观察链统一切到 shared owner，`PostProcessingStage` 与 Forward/Deferred pipeline 对外也都只继续暴露 shared 版本；全仓复核后，确认 Bloom 自身这组三个 raw getter 已只剩 declaration，没有任何真实调用面。
- 直接收益：这一步把 bloom 这组 graph 输出又少掉了一层“内部还留着 raw 同义口”的死契约。后续继续审 postprocess/bloom 边界时，不需要再额外区分“外层都按 shared owner 走了，但 Bloom 类本身还保留一组没人用的 raw getter”。
- 当前停止线：这一步只删除确认无 consumer 的 Bloom raw getter，没有改 `PostProcessingStage` execute 仍可返回 raw `RenderImage*` 的兼容签名，也没有扩大到 bloom descriptor/update 或 postprocess graph 接口重设计；因此它是 dead contract 清理，不是新一轮 bloom API 改造。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/remove-dead-bloom-raw-getters.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=warn --log-detail-level=error"`：进程正常退出，输出文件 `/tmp/remove-dead-bloom-raw-getters.png` 已生成
- 2026-07-16：`RenderSharedResourceProvider` / editor viewport 这条 BRDF LUT 观察与绑定链也开始直接沿用 shared owner 真相，而不再在 provider 边界公开一条 raw `RenderImage*` 同义出口。此前 `_sharedResources.pbrLUT` 明明已经是稳定的 `shared_ptr<RenderImage>`，但 provider 仍然通过 `getBrdfLutTexture()` 向外暴露裸指针，environment lighting descriptor set update 也会在内部把这份 owner 再降成 raw 缓存；editor debug 槽位随后又从这根 raw 指针反查 image/view。现在 provider 对外只保留 `getBrdfLutTextureShared()`，editor viewport 直接消费 shared owner；environment lighting descriptor update 与绑定缓存也同步按 shared owner 比较/传递 BRDF LUT，再只在真正写 descriptor 的最后一跳取 image view。
- 直接收益：BRDF LUT 这条共享环境资源链终于和前面已经收过的 viewport、postprocess、SSAO、environment snapshot/debug preview 一样，在 runtime/provider/editor 边界保留 owner 真相。后续继续审 shared resource provider 或 editor debug 观察面时，不需要再解释“PBR LUT 明明已经是 shared owner 资源，但 provider 还另外开了一条 raw getter”这层不对称。
- 当前停止线：这一步只收了 BRDF LUT 在 provider/export 与 editor debug 观察面的 shared-owner 边界，没有去改 environment descriptor set 仍然需要 `Texture` 的 cubemap/irradiance/prefilter 协议，也没有扩大到 light pass 或材质采样类型重设计；因此它是剩余 compatibility adapter 的一小刀，不是 environment 资源全链重写。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/brdf-lut-owner-boundary.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=warn --log-detail-level=error"`：进程正常退出，输出文件 `/tmp/brdf-lut-owner-boundary.png` 已生成
- 2026-07-16：`PostProcessingStage` 和 `DeferredRenderPipeline` 上一组已经没有真实 consumer 的 raw graph-output getter 也已继续删除，包括 bloom extract / blur / composite、prepared postprocess output，以及 `DeferredRenderPipeline::getSSAOTexture()`。前面几批已经把 bloom/postprocess prepared output、Deferred SSAO snapshot 和 runtime/debug/export 链都切到 shared owner 当前帧真相；这次回查调用面后，确认剩余 raw getter 只剩 stage 内 declaration 和 Deferred 末端一处“先判 raw，再取 shared”的旧分支。现在 Deferred 主图末端直接以 `getPreparedOutputImageShared()` 作为唯一判断与缓存依据，死掉的 `getSSAOTexture()` 也随之移除。
- 直接收益：这一批把 postprocess/SSAO 这组 graph 输出的最后一层“名义上还能拿 raw、实际上已经没人该这样用”的旧逃生口收掉了。后续继续审 Deferred 当前帧输出或 postprocess 边界时，不需要再区分“shared owner 才是真相，但 stage/pipeline 里还藏着几条零散 raw getter”。
- 当前停止线：这一步只删掉确认无 consumer 的 raw getter，并把 Deferred 末端判断改成 shared owner，不扩大成 `PostProcessingStage`/pipeline 对外接口重设计；像仍然真实消费 `IImageView*` 的 debug slot、descriptor 绑定和其他兼容层没有被混进本批。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/remove-dead-postprocess-raw-getters.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=warn --log-detail-level=error"`：进程正常退出，输出文件 `/tmp/remove-dead-postprocess-raw-getters.png` 已生成
- 2026-07-16：`IRenderPipelineDebugOutputs` 上一组已经没有真实 consumer 的 raw `RenderImage*` 输出接口已删除，包括 viewport output、postprocess output、bloom extract/blur/composite 这几类 getter。前面几批把 runtime/editor 的调试观察链逐步切到 shared owner catalog 后，`RenderRuntime::buildPipelineDebugOutputCatalog()` 实际已经直接从 Forward/Deferred pipeline 取 shared owner；全仓复核确认这组 raw debug getter 只剩接口声明和 override，自身不再承载独立调用价值。现在它们从 `IRenderPipelineDebugOutputs` 以及 Forward/Deferred override 一起移除。
- 直接收益：这批把一组“看起来还是公共调试输出协议、实际上没有真实下游”的 raw image 出口清掉了。这样后续继续收 graph output / debug output 边界时，不需要再把 shared owner 主路径和一套空壳 raw 接口同时维护，也更不容易误导后续工作又从 `RenderImage*` 方向补回一层兼容面。
- 当前停止线：这一步只删除确认无 consumer 的 raw debug 输出接口，没有动 `PostProcessingStage` 内部仍在本地使用的 raw getter，也没有把 `IRenderPipelineDebugOutputs` 整体替换成一套新的 shared-owner interface；因此它是 dead contract 清理，不是一次更大范围的调试 API 重构。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/remove-dead-raw-debug-outputs.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=warn --log-detail-level=error"`：进程正常退出，输出文件 `/tmp/remove-dead-raw-debug-outputs.png` 已生成

- 2026-07-16：Deferred 主链里 `RenderGraphRegistry -> DeferredRenderPipeline -> LightStage` 之间的 SSAO 输出传递，开始保持 shared owner 语义而不再在 stage 边界掉回 raw `RenderImage*`。此前 `_currentSSAOOutput` 虽然已经由 graph registry 以 `shared_ptr<RenderImage>` 形式解析出来，但 `LightStage::setSSAOTexture()` 仍只接收裸指针，导致主图 stage 边界这一步又回到了“descriptor 刷新阶段假定 owner 还在别处活着”的旧前提。现在 `LightStage` 直接持有 `std::shared_ptr<RenderImage>`，Deferred 在 init / frame sync / graph execute / failure reset 这些切换点都把 shared owner 直接传进去。
- 直接收益：这批把 Deferred 主链上一条真实在用的 graph output -> stage consumer 边界，从 raw 引用重新收回到 owner-aware 语义。后续如果继续收 `_currentPostprocessOutput` 或其他 graph 输出 consumer，就不需要再先解释“pipeline state 已经是 shared owner，但 stage 内部又只留了一根裸指针”这层不对称。
- 当前停止线：这一步只收了 SSAO 输出进入 `LightStage` 的边界，没有扩大到 `IRenderPipelineDebugOutputs`、postprocess 输出接口或更高层 editor/runtime catalog；也没有改 `LightStage` 最终写 descriptor 时仍只消费 image view 的事实。因此它是 Deferred 主图 owner 对齐的一刀，而不是整套 debug/output API 重写。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/deferred-ssao-owner-alignment.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=warn --log-detail-level=error"`：进程正常退出，输出文件 `/tmp/deferred-ssao-owner-alignment.png` 已生成

- 2026-07-16：`DetailsView` 的 skybox cubemap face preview 也开始脱离 “必须先有 compat `Texture` 才能显示” 的旧 gate。此前这块 UI 虽然实际展示的是 `ResourceResolveSystem` 预先构建好的 face preview views，但入口判断仍然写死要求 `preview.cubemapTexture`、`getImageShared()` 和 `getImageView()` 全都存在；这会把 editor 详情面重新绑回 compat texture 语义。现在它改为按 `bHasRenderableCubemap + 至少一个 face preview view 可用` 决定是否显示，从而和已经完成的 preview-owner/state-owner 收口保持一致。
- 直接收益：editor 详情面这条真实观察链不再把 “state 已有 renderable cubemap / owner 真相” 再次降级成 compat texture 才允许可视化。后续如果 skybox preprocess 结果主要以 `RenderImage` owner 语义继续推进，这个 UI consumer 不会再因为 compat wrapper 缺失而把本来可用的 face preview 错判成 unavailable。
- 当前停止线：这一步只收了 `DetailsView` skybox preview 的显示 gate，没有新增 environment details preview，也没有改 descriptor、runtime consumer 或 preview view 的生成逻辑；因此它是一个活跃 editor consumer 的 compat 清理，而不是新的 UI 功能扩展。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/detailsview-skybox-preview-owner-gate.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=warn --log-detail-level=error"`：进程正常退出，输出文件 `/tmp/detailsview-skybox-preview-owner-gate.png` 已生成

- 2026-07-16：`RenderFrameExtractor` / `RenderFrameData` 上一条只写不读的 skybox/environment compat 快照出口已删除。此前 extractor 每帧仍会把 scene skybox cubemap 与 environment irradiance 填进 `RenderFrameData::skybox`，但全仓搜索确认这份 snapshot 没有任何真实 consumer；真正的 Deferred / Forward skybox 消费都已经走各自 runtime/provider/descriptor 链。现在 `RenderSkyboxData`、`RenderFrameData::skybox` 与 `RenderFrameExtractor::extractSkybox()` 一起移除，extractor 也顺带不再为了这条死出口依赖 `ResourceResolveSystem`。
- 直接收益：这批不是“继续给旧 compat 面补 owner 语义”，而是直接删掉一个已经没有消费方的旧数据面。这样后续继续收 environment/skybox compat 时，注意力会更集中在真实 runtime consumer，而不是被 `RenderFrameData` 上一个看起来还活着、实际上没人读的旧出口分散掉。
- 当前停止线：这一步没有改 Forward/Deferred 的 skybox descriptor 或 environment 绑定主链；也没有去动真正仍在运行时使用的 preview/provider/query 路径。它只删除确认无下游的 frame snapshot compat 数据，因此属于低风险清理，而不是新一轮环境资源协议迁移。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/render-frame-extractor-no-skybox-snapshot.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=warn --log-detail-level=error"`：进程正常退出，输出文件 `/tmp/render-frame-extractor-no-skybox-snapshot.png` 已生成

- 2026-07-16：Deferred light pass 导入 environment cubemap / irradiance / prefilter 时，开始优先使用 `RenderImage` owner，而不再默认绕回 compat `Texture`。这次在 `ResourceResolveSystem` 补上了 scene skybox / environment render-image shared query，`RenderSharedResourceProvider::EnvironmentLightingTextureSet` 也同时携带 render-image owner 与 texture snapshot；Deferred 主图导入 `DeferredLight.Environment.Cubemap/Irradiance/Prefilter` 时，若 owner 已存在就直接按 `RenderImage` import，只在资产 fallback / descriptor 兼容路径上继续保留 `Texture`。
- 直接收益：main render path 不再把 preprocess/runtime state 中已经明确的 owner 真相重新降级成 compat texture 再导入 graph。这样 environment lighting 这条链从 runtime state -> provider snapshot -> Deferred graph import 的 owner 语义终于连成一条线，后续继续清剩余 compatibility adapter 时，不需要再先分辨“当前 light pass 拿到的是 owner 还是 wrapper”。
- 当前停止线：这一步只收了 Deferred graph import 的资源导入边界，没有改 descriptor set、材质采样或 asset-only fallback 仍然依赖 `Texture` 的协议；也没有扩大到 Forward 或更高层环境资源消费面。下一步仍应该继续沿 environment/skybox 的 shared query 与 runtime consumer 清 compat，而不是现在就强推材质/descriptor 全链切类型。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/environment-deferred-import-owner.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=trace --log-detail-level=error"`：日志确认 `Saved screenshot: /tmp/environment-deferred-import-owner.png`，且 `DeferredLight.Environment.Irradiance/Prefilter` 只在 preprocess 完成时各出现一次合法 replacement，未观察到持续 churn

- 2026-07-16：editor 的 skybox / environment debug preview 也开始优先消费 `RenderImage` owner，而不再把 `Texture` compat 当成唯一观察面。此前 `ResourceResolveSystem` 虽然已经在 runtime state 中补回了 preprocess 结果的 `RenderImage` owner，但 `getSkyboxPreview()` / `getEnvironmentLightingPreview()` 暴露给 editor 的仍然主要是 `Texture*`，`RenderRuntimeEditorViewport` 也会从这份 compat texture 再回取 `image/view` 组装 debug slot。现在 preview info 会显式带出 cubemap / irradiance / prefilter 的 `RenderImage` owner；editor 组装 skybox/environment preview 槽位时优先从 owner 取 image，再只把 face/mip view 作为显示视图，资产 cubemap 路径则继续 fallback 到 `Texture`。
- 直接收益：这条 debug/观察面不再把“state 内已有的 owner 真相”重新降回 compat texture 再往外传。对于 environment preprocess 这类我们已经高度依赖 editor 观察面的回归排查，preview consumer 本身终于和前面的 runtime state 收口到同一套 owner 语义，后续继续压缩 compat 面时也少了一层 editor 特例。
- 当前停止线：这一步没有改 descriptor set、材质采样、light pass graph import 等仍然真实依赖 `Texture` 的消费面；它只收了 editor preview 这条观察链。如果继续推进，下一优先级仍应放在 shared query / runtime consumer 的逐步收口，而不是为了形式统一去重写材质/descriptor 协议。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/environment-preview-owner.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=trace --log-detail-level=error"`：日志确认 `Saved screenshot: /tmp/environment-preview-owner.png`，environment preprocess 完成后仍只出现单次合法 replacement

- 2026-07-16：skybox / environment offscreen preprocess 的最终 owner 真相开始回收到 `ResourceResolveSystem` runtime state 内的 `RenderImage`，而不是继续把 compat `Texture::wrap()` 当作唯一事实源。此前 cylindrical->cubemap、cubemap->irradiance、cubemap->prefilter 在 GPU 完成后都会先拿到 `RenderImage` 输出，但 `ResourceResolveSystem` 会立刻只保留一份 `Texture` wrapper，导致 preview/building/后续收口都继续围着 compat 语义转。现在 `SkyboxRuntimeState` 与 `EnvironmentLightingRuntimeState` 都会显式缓存 preprocess 产物的 `RenderImage` owner；preview face/mip view 重建与 `has*Map()` 判断优先消费这份 owner，兼容 `Texture` 仍保留给现有 descriptor / shared query consumer。
- 直接收益：offscreen preprocess 结果的 owner truth 和 plan 里 Phase 4/7 的目标终于更一致了——state 不再只有“一份由 `Texture::wrap()` 代持的 image/view”，而是先记住真正的 `RenderImage` owner，再按需给旧消费面保留 compat texture。这让后续继续收 environment/skybox shared query 或 preview consumer 时，不需要再先把 state 本身从 compat 语义里解开。
- 当前停止线：这一步没有删除 public/shared `Texture` 查询，也没有改动 `RenderSharedResourceProvider`、`RenderFrameExtractor`、editor preview 对 `Texture` 的消费协议；它只是先把 runtime state 的 owner truth 从 compat texture 中剥出来。下一步若继续推进，应优先考虑把 shared query / preview consumer 逐步切到 `RenderImage` 或 image/view 语义，而不是在 state 内再新增平行真相。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - 编辑器 smoke 待本批提交前完成

- 2026-07-16：scene skybox / environment 在 provider 层残留的 raw texture 查询旁路也已删除。此前 `RenderSharedResourceProvider` 虽然已经能返回 shared-owner 的 `EnvironmentLightingTextureSet`，但 `getSceneSkyboxDescriptorSet()` 以及一组私有 `findScene*Texture()` helper 仍会回头经 `ResourceResolveSystem` 走一遍 `Texture*` 查询，再把结果立刻喂回 descriptor update；这让 shared-owner 真相已经建立后，provider 内部却还保留一条 raw 旁路。现在这组 raw helper 已删除，provider 直接消费 `ResourceResolveSystem` 的 shared skybox/environment 查询，再在真正需要写 descriptor 的最后一跳显式 `.get()`。
- 直接收益：environment / skybox 这条链又少掉了一层“shared snapshot 已经是事实源，但中间层还保留 raw 同义出口”的 compatibility 数据面。后续如果继续清理 `Texture::wrap()` 或进一步压缩 environment preprocess 最终接管边界时，不需要再分心判断 provider 私有 raw helper 是否还藏着另一条旧路径。
- 当前停止线：这一步删掉的是 provider 内部的 raw query compatibility，并没有动 `ResourceResolveSystem` 在最终接管 offscreen 结果时仍保留的 `Texture::wrap()` 语义对象，也没有改变 descriptor set 最终仍需绑定 `Texture` / `ImageView` 这一事实；所以下一优先级依然是继续收剩余 compatibility adapter，而不是把 environment 直接硬改成另一套资源类型。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/environment-compat-cleanup.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=trace --log-detail-level=error"`：日志确认 `Saved screenshot: /tmp/environment-compat-cleanup.png`，environment preprocess 完成后仍只出现单次合法 replacement

- 2026-07-16：environment lighting 的 runtime/provider/pipeline snapshot 现在也开始保留 shared owner，而不再只在 `RenderSharedResourceProvider::EnvironmentLightingTextureSet` 与 `DeferredRenderPipeline::_currentEnvironmentLightingTextures` 里缓存 raw `Texture*` / `RenderImage*`。这次补齐了 `ResourceResolveSystem` 的 cubemap/prefilter shared 查询，并把 scene environment texture set 改成 shared-owner snapshot：provider 解析 scene/fallback environment 资源时直接返回 `shared_ptr<Texture>` / `shared_ptr<RenderImage>`，Deferred 则继续在当前帧快照里保留这份 owner，再从快照导入 light pass graph。
- 直接收益：environment lighting 这条链终于和 viewport、postprocess、debug catalog、automation screenshot 等前几批已经收过的路径对齐到同一份 owner 语义。后续如果 environment cubemap / irradiance / prefilter 在 frame boundary 发生 preprocess 完成、replacement 或 clear，runtime 到 Deferred graph import 之间不再额外依赖“raw texture 指针此刻刚好还活着”这个隐含前提。
- 调查结论：最新 trace smoke 里 `DeferredLight.Environment.Irradiance` 与 `DeferredLight.Environment.Prefilter` 仍会在 preprocess 完成时各出现一次 replacement；这次确认它们是从 fallback environment 资源切到真实 offscreen preprocess 产物的单次合法 replacement，而不是像之前 `Presentation.Output` 那样的持续性 imported-contract 漂移。因此这批不再试图为了“把日志压到 0”去掩盖这类真实资源替换，而是把优先级放在 owner snapshot 一致性上。
- 当前停止线：这一步只收了 environment lighting snapshot 的 owner 边界，并没有删除 `ResourceResolveSystem` 在最终接管 skybox/environment 结果时仍保留的 `Texture::wrap()` compatibility 层；那部分属于后续 `剩余 compatibility adapter` 的继续清理，而不是本批强行扩成 environment 全链重写。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/environment-owner-snapshot.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=trace --log-detail-level=error"`：日志确认 `Saved screenshot: /tmp/environment-owner-snapshot.png`；`DeferredLight.Environment.Irradiance/Prefilter` 只在真实 preprocess 完成时各出现一次 replacement，未观察到持续性 churn

- 2026-07-16：swapchain acquire/present 现在明确作为 graph 外边界保留在 runtime/backend 层，而 presentation graph 与 presentation screenshot graph 都改为显式遵守同一份 imported-image contract。`RenderRuntimeFrame` 在导入当前 swapchain image 作为 `Presentation.Output` 时，不再继承 mutable compatibility seed，而是固定声明 `initialLayout = PresentSrcKHR`；`AppScreenshotCapture` 也同步把 screenshot copy graph 的 imported source layout 参数显式化，viewport/postprocess 走 `ShaderReadOnlyOptimal -> ShaderReadOnlyOptimal`，presentation 则走 `PresentSrcKHR -> PresentSrcKHR`。
- 直接收益：presentation pass、presentation screenshot 与 acquire/present lifecycle 不再靠“当前 image compatibility layout 恰好是什么”这种隐式状态耦合。此前 per-backbuffer executor 已经消掉持续性的 `Presentation.Output` replacement churn，但每个 backbuffer 首帧仍会因为 imported desc 的 initial-layout 从 `Undefined` 漂到 `PresentSrcKHR` 而触发一次 replacement；现在这层漂移也被收掉了。最新 trace smoke 日志里已不再出现 `Presentation.Output` replacement，说明 presentation imported identity 和 graph 外 contract 已经稳定下来。
- 当前停止线：这一步定义清楚的是 swapchain image 进入 / 离开 graph 的 contract，不代表 acquire/present 本身要迁进 graph，也不代表所有 imported image 都已经有同样明确的 graph 外边界。下一优先级仍然应该放在 Deferred/environment replacement 与剩余 compatibility adapter，而不是继续把 acquire/present 过度 graph 化。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/present-boundary.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=trace --log-detail-level=error"`：日志确认 `Automation requested screenshot...`、`Saved screenshot: /tmp/present-boundary.png`，且未再出现 `Presentation.Output` replacement；输出文件 `/tmp/present-boundary.png` 已生成（sha1 `b083648ce32e2ecf430ceb66c3546c6b8bcf9420`）

- 2026-07-16：`AppScreenshotCapture` 的 copy/readback 已不再手写 `vkCmdCopyImageToBuffer + transitionImageLayoutAuto() + bufferMemoryBarrier()`，而是改为复用统一的 RenderGraph copy/readback contract。具体做法是：先补齐 `ICommandBuffer::copyImageToBuffer()` 与 `RGRenderContext::copyTextureToBuffer()`，再让 screenshot request/record 两条链都通过 imported texture + imported readback buffer 的单 pass graph 执行拷贝，并继续依赖 imported texture final-layout contract 把 viewport/postprocess source 恢复到 `ShaderReadOnlyOptimal`、presentation source 恢复到 `PresentSrcKHR`。
- 直接收益：Phase 10 里 screenshot 终于不再是外围 GPU 工作流里的手写 Vulkan 例外。当前 editor screenshot 与非-editor/offscreen screenshot 都开始站到同一条 graph/executor/resource-state 语义上，后续若继续查 screenshot 与 postprocess replacement、presentation rebuild、submit-time lifetime 的交界，不需要再先绕回一段私有 `vkCmdCopyImageToBuffer` 逻辑。
- 当前停止线：这一步收的是 screenshot copy/readback 本身，不代表 swapchain acquire/present 的 graph 外边界已经完全定义清楚；presentation capture 虽然已经走 graph copy，但 acquire/present 仍由 runtime/present backend 驱动。下一步更值得继续的是把这层边界写清，而不是继续在 screenshot 内部加更多特例。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:AppScreenshotCaptureTest.*:AppAutomationConfigTest.*"` 53/53 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=80 --screenshot=/tmp/graph-screenshot-editor.png --screenshot-frame=60 --screenshot-target=editor --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=info --log-detail-level=error"`：日志确认 `Automation requested screenshot...` 与 `Saved screenshot: /tmp/graph-screenshot-editor.png`
- 2026-07-16：presentation pass 不再让单个持久 `RenderGraphExecutor` 在多个 swapchain backbuffer 之间来回复用同一个 imported handle。此前 `_presentationGraphExecutor` 只有一份，而 `Presentation.Output` 在运行时会随着当前 swapchain image 在 0/1/2 号 backbuffer 间轮转；这会让 registry 每帧都把“同一个 graph handle 指向了另一张 native image”判成 replacement，并持续打印 `RenderGraph registry replacing texture 'Presentation.Output'` 与对应的 deferred-deletion flush。现在 presentation executor 改为按 swapchain image 一一对应持有：每个 backbuffer 都有自己的 `RenderGraphExecutor` / registry，presentation graph 只在当前 image 对应的 executor 上执行。
- 直接收益：`Presentation.Output` 的 replacement churn 不再是持续性噪音。60 帧 trace smoke 下，replacement 只会出现在各个 backbuffer 第一次从 `Undefined` 稳定到 `PresentSrcKHR` 的早期复用窗口，之后不再每帧刷 `Presentation.Output` replacement，也不再伴随每帧 1 次的 DDQ flush。这样后续再看 registry replacement / deferred deletion 日志时，presentation 不会继续淹没真正异常的 replacement 信号。
- 当前停止线：这一步收的是 “per-backbuffer executor identity” 这层持续 replacement 问题，还没有继续改 imported image 的 initial-layout contract；因此前几帧每个 backbuffer 首次稳定时仍可能有一次性 replacement。若后续要把 presentation replacement 收到完全静默，应该继续调查 imported `initialLayout` 是否需要从 replacement identity 中剥离，或在 swapchain image 建立时就显式种下更稳定的 seed layout。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `make test t=ya r_args="RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*"` 59/59 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=60 --log-level=trace --log-detail-level=error"`：`Presentation.Output` replacement 只出现在 frame 3-5，之后 60 帧内未再持续出现
- 2026-07-16：automation screenshot 现在新增了显式的最早触发帧配置：`--screenshot-frame=<N>` / `screenshot.frame`。这次 IBL 回归排查里暴露出的最大误判，其实不是“当前修复没生效”，而是 automation 一直按 `screenshotWarmupFrames + screenshotSettleFrames` 在早期帧抓图，而 `--exit-after-frame=1500` 只决定进程什么时候退出，不会自动把截图延迟到 1500 帧。现在 `AppAutomationOptions`、CLI 和 automation config 都有单独的 screenshot frame gate；当显式设置该 gate 时，它会优先于默认 warmup 语义，日志也会打印真正请求截图的帧号，因此像 environment preprocess、late-frame reflection、pipeline switch settle 这类问题，不再需要靠猜 warmup 语义来判断自动化图是不是可信。
- 直接收益：固定场景/固定机位的视觉回归验证终于多了一条“截图实际发生在第几帧”的显式证据。后续再做 IBL、skybox、postprocess 或类似需要晚帧稳定的基线时，不会继续把“退出帧已很晚”和“截图也一定在晚帧”混为一谈。
- 当前停止线：这一步先收的是 screenshot trigger timing contract，还没有把 screenshot copy/readback 本身吸收到 RenderGraph，也没有解决 editor screenshot 与 manual viewport 观察在所有 case 下都必然一致的问题；它只是先把最容易误导调试判断的时间语义收口。
- 验证结果：
  - `make b t=HelloMaterial` 待本批统一验证
  - `make test t=ya r_args="RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*"` 待本批统一验证
  - `make r t=HelloMaterial r_args="--exit-after-frame=1500 --screenshot-frame=1500 --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 --log-level=warn --log-detail-level=error"` 待本批统一验证
- 2026-07-16：`RenderRuntime` 上两条已经没有实际消费者的 raw frame-output getter 也已删除：`getPostprocessOutputImage()` 与 `getActiveViewportImage()`。在前几批把 automation frame context、debug catalog 和 editor viewport 都切到 shared-owner 之后，这两个 raw getter 只剩 declaration/definition，本身不再提供任何独立价值，继续保留只会给后续调用点留下“还能从 runtime 再拿一份裸当前帧输出”的旧逃生口。现在 runtime 对外只保留 shared 版本作为当前帧输出 owner 真相；如果外层真要 raw view，必须在自己持有 owner 的前提下显式派生，而不是再从 runtime 取一份无 owner 背书的裸结果。
- 直接收益：这一步不改运行时行为，但把 runtime public API 面继续收紧到了我们最近几批已经建立起来的 owner-aware 语义上。后续再审 editor/automation/debug 之外的调用方时，不需要继续区分“shared getter 是新真相，但 runtime 里还有一对历史 raw getter 可以偷偷绕回去”。
- 当前停止线：这一步只删了当前确认为无消费者的 runtime raw getter，没有扩大到 `IRenderPipelineDebugOutputs` 这类仍承担兼容职责的接口层；后续若要继续删 raw 接口，仍然需要先证明调用面已经真正清空。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*:OffscreenAsyncTest.*:AppScreenshotCaptureTest.*'` 74/74 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=400 --log-level=info --log-detail-level=error"` 退出码 0
- 2026-07-16：automation screenshot 的 frame-context/render-image 传递现在也改成了 owner-aware，不再把当前帧 postprocess / viewport 输出先降成裸 `RenderImage*` 再交给 `AppScreenshotCapture::request()`。此前 `AppFrameLoop -> AppAutomation::onFrameCompleted() -> handleScreenshotAutomation()` 这段链路虽然最终会在 request 内把 source image 抓成 `shared_ptr<IImage>` 放进 offscreen job，但在 runtime 到 automation 的边界上，owner 真相已经先掉成 raw 了。现在 `AppAutomationFrameContext`、`RenderRuntime` shared getter 与 screenshot request 签名统一改成直接传 `shared_ptr<RenderImage>`；这样 request 选择 source 的窗口内不再依赖“当前帧 render-image wrapper 还恰好活着”，owner 真相会一路带到真正开始排队 screenshot job 的地方。
- 直接收益：automation screenshot 这条链终于和 editor viewport、debug catalog、presentation screenshot 一样，开始在跨层边界保留当前帧 render-image owner，而不是只在更深一层 job lambda 里补救性地抓 `IImage`。后续如果继续排查 automation screenshot 与 pipeline switch / postprocess replacement / frame-boundary rebuild 的交界，这里不再是一个 runtime 外围仍然用 raw render-image 的例外。
- 当前停止线：这一步只收了 automation frame-context 到 screenshot request 的 owner 传递，不代表所有 automation artifact 路径都已经 shared-owner 化；像 RenderDoc capture 相关状态本来就不是 render-image owner 模型，不应为了写法统一硬混进来。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*:OffscreenAsyncTest.*:AppScreenshotCaptureTest.*'` 74/74 通过
  - 新增 `AppScreenshotCaptureTest.ViewportRequestRetainsSourceImageAfterCallerDropsRenderImageOwner`
  - `make r t=HelloMaterial r_args="--exit-after-frame=400 --log-level=info --log-detail-level=error"` 退出码 0
- 2026-07-16：`RenderPipelineDebugOutputCatalog` 里的 render-image 输出现在也开始直接携带 shared owner，而不再把 viewport/postprocess/bloom 这些当前帧图像统一降成裸 `RenderImage*`。此前 runtime 在组装 debug catalog 时只保留 raw pointer，editor viewport/debug 再立刻从这些 raw 输出回取 `getImageShared()`；这让 owner 真相明明已经存在于 Forward/Deferred pipeline 与 postprocess/bloom stage 当前帧 snapshot 里，却又在 runtime/export 边界掉了一次。现在 catalog 会直接保存 viewport/postprocess/bloom extract/blur/composite 的 shared owner，Bloom/PostProcessing/Forward/Deferred 只补最小 shared getter，editor debug slot 直接消费这些 owner，而不是再从 raw image 反查。
- 直接收益：runtime debug/export 这一层终于和前面已经收过的 editor 主 viewport、Deferred SSAO debug slot、pipeline postprocess output 一样，开始把 owner 真相带到真正的消费边界。后续如果继续排查 postprocess graph replacement、viewport rebuild 或 debug UI 刷新时的生命周期问题，不需要再把 debug catalog 当成一个“中间层又把 shared owner 降成 raw”的例外。
- 当前停止线：这一步只收了 debug catalog 里的 render-image 输出，`viewportDepthTexture`、shadow view 这些非 `RenderImage` 导出仍然保持原语义；如果后续继续收口，要先确认它们的 owner 真相是否同样清晰存在，避免把不同资源模型硬揉成一类。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*:OffscreenAsyncTest.*:AppScreenshotCaptureTest.*'` 73/73 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=400 --log-level=info --log-detail-level=error"` 退出码 0
- 2026-07-16：Deferred debug views 导出的 SSAO 槽位现在也不再把当前帧输出降成一根裸 `RenderImage*`。此前 `DeferredRenderPipeline::buildDebugViews()` 把 `_currentSSAOOutput` 退化成 raw pointer，`RenderRuntime::appendDeferredDebugSlots()` 再立刻从这根裸指针回取 `getImageShared()` / `getImageView()` 组装 editor debug slot；也就是说 owner 真相明明还在 pipeline 当前帧 snapshot 里，却在 debug/export 边界又掉了一次。现在 `DeferredPipelineDebugViews` 会直接带出 SSAO 的 shared owner，editor 侧则显式保存对应的 `ownedView` 和 `image`，不再隐含依赖这份 raw `RenderImage*` 在 slot 消费期间“刚好还活着”。
- 直接收益：Deferred debug/export 链和前面已经收过的主 viewport、postprocess prepared output、screenshot presentation source 一样，开始把 owner 真相保留到真正消费 debug slot 的边界。后续继续排查 editor debug 面与 graph replacement / viewport rebuild 的交界时，SSAO 不再是一个额外的裸指针例外。
- 当前停止线：这一步只收了 Deferred debug views 里的 SSAO slot，不代表所有 debug slot 都已经逐条切成 owner-aware；剩余输出仍然要按价值继续审，但不混进本批。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*:OffscreenAsyncTest.*:AppScreenshotCaptureTest.*'` 73/73 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=400 --log-level=info --log-detail-level=error"` 退出码 0
- 2026-07-16：editor 主 viewport 输出现在也改成了 owner-aware snapshot，而不再只把当前帧最终图像降成一份裸 `IImageView*` 塞进 `EditorViewportContext`。此前 `RenderRuntime::updateEditorViewportContext()` 会根据 postprocess / viewport output 只挑一个 raw view 传给 editor；一旦 pipeline 当前帧输出在 graph replacement、postprocess replacement 或 frame-boundary rebuild 后发生 owner 变更，editor 侧这条主显示链仍然依赖“底层 `RenderImage` 恰好还没被释放”的隐含前提。现在 `EditorViewportContext` 会显式保存选中的 `RenderImage` shared owner，raw `viewportImageView` 只作为从 owner 派生出的便捷视图；Forward / Deferred 也各自补了最小 shared getter，把“最终 editor viewport 应该显示哪张图”的 owner 真相保持在 runtime/pipeline 边界，而不是再让 editor 缓存一根裸 view 指针充当事实源。
- 直接收益：editor 主 viewport 终于和前面已经收过的 presentation screenshot、Deferred/Forward postprocess output、viewport attachment snapshot 站到同一条生命周期语义上。后续如果继续排查 graph registry replacement、pipeline switch 或 viewport rebuild 时的 editor 观察面，这里不再是一个“主链都拿 owner，只有 editor 主图还靠裸 view”的例外。
- 当前停止线：这一步只收了 editor 主 viewport 的 owner retention，不代表所有 editor/debug 输出都已完全 shared-owner 化；像 Deferred debug views 里仍有少数 raw export，可继续按价值再逐条审，但不混进本批。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*:OffscreenAsyncTest.*:AppScreenshotCaptureTest.*'` 73/73 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=400 --log-level=info --log-detail-level=error"` 退出码 0
- 2026-07-16：Forward pipeline 当前 postprocess 输出现在也改成了 owner-aware snapshot，而不再只缓存一份裸 `RenderImage*`。此前 `ForwardRenderPipeline::finalizeViewportPass()` 在 `_postProcessStage.execute()` 成功后，只把返回的 raw `RenderImage*` 填进 `_currentPostprocessOutput`；这和 Deferred 已经持有 shared output owner、`PostProcessingStage` 也已经提供 `getPreparedOutputImageShared()` 的现状不一致，等于把 graph-backed postprocess 的 owner 真相又在 Forward 边界降回了裸指针。现在 Forward 直接缓存 `PostProcessingStage` 的 prepared output shared owner，对外 raw getter 维持不变，但生命周期真相已前移到 pipeline 当前帧 snapshot。
- 直接收益：Forward 与 Deferred 在“graph 外缓存最终后处理输出”这件事上终于采用同一种 ownership 语义。后续如果继续排查 pipeline switch、shutdown 或 postprocess graph executor replacement，Forward 不再是一个额外依赖“裸指针此刻刚好还有效”的例外面。
- 当前停止线：这一步只收了 Forward 当前 postprocess 输出 owner，不代表 Forward 所有 debug/export 面都已逐条 owner-aware 审完；后续仍可继续看 viewport/depth/shadow 之外是否还有类似的 raw snapshot 残留。
- 验证结果：
  - `xmake b ya-testing` 通过
- 2026-07-16：editor/presentation screenshot automation 现在会把当前 presentation `RenderImage` 的 shared owner 一起带进 screenshot state，而不是只在 request/record 边界上传裸 `RenderImage*`。此前 non-editor/offscreen 截图已经会在 job lambda 中捕获 `shared_ptr<IImage>`，但 editor 路径仍然是 `AppFrameLoop -> AppAutomation -> AppScreenshotCapture::recordPresentationCapture()` 逐层传裸指针；如果 screenshot request 和真正录制之间发生 swapchain rebuild / presentation wrapper replacement，这条链没有自己的 owner snapshot，只能隐含依赖 runtime 当前帧对象“还没被换掉”。现在 `AppAutomationFrameContext` 改为携带 shared presentation image，`AppScreenshotCaptureState` 在 pending presentation capture 窗口内保存这份 owner，录制函数直接从 state 取图，不再要求调用侧重新传 raw image。新增 `AppScreenshotCaptureTest.EditorRequestRetainsPresentationOwnerUntilReset`，锁住“editor screenshot request 之后，即使外部局部 shared_ptr 已释放，state 仍会保活 presentation source，直到 capture reset/完成”为止。
- 直接收益：automation/editor screenshot 这条链终于和最近几批 graph/offscreen keepalive 修复站到同一边——需要跨帧/跨录制窗口保活的 imported/presentation source，不再只靠外层调用时机碰巧正确。后续如果继续排查 presentation rebuild、editor screenshot 与 runtime replacement 的交界，这里不再是一个裸指针例外。
- 当前停止线：这一步补的是 editor screenshot 在“request 到 record”窗口内的 source owner 保活，不代表 presentation screenshot 的 copy/transition 全链已经完全 graph 化；后续仍可继续看是否需要把 presentation capture 本身进一步吸收到更统一的 imported-resource 生命周期合同里。
- 验证结果：
  - `xmake b ya-testing` 通过
  - `ya-testing --gtest_filter='AppScreenshotCaptureTest.*'` 1/1 通过
- 2026-07-16：`RenderGraphResourceRegistry` 现在也会把 imported buffer 的 retained owner 通过 `DeferredDeletionQueue` 退休，而不是只在 texture 侧有 GPU-safe release contract。此前 imported buffer 在 registry `prune/switch-to-owned/replace/clear` 这些出口上都会直接销毁 `RGImportedBufferDesc::retainedResources`；这和 imported texture 已经走 DDQ 的行为不对称，也让 shutdown / replacement / graph 清理边界继续依赖“buffer owner 立刻释放也没事”的隐含前提。现在 registry 新增统一的 retained-owner 退役 helper，并补上 `RenderGraphCoreTest.ResourceRegistryPruneDefersImportedBufferKeepAliveReleaseThroughDeletionQueue` 与 `RenderGraphCoreTest.ResourceRegistryClearDefersImportedBufferKeepAliveReleaseThroughDeletionQueue`；原有 imported buffer refresh/prune tests 也改成对全局 DDQ 单例状态稳健，不再把“队列尚未初始化”当作隐藏假设。
- 直接收益：imported buffer 与 imported texture 在 registry replacement/prune/clear 这层终于对齐到同一条 deferred-deletion contract。后续继续查 startup/shutdown、一帧外 replacement 或 runtime 常驻 executor 清理问题时，不需要再把 buffer 侧当成一个语义例外。
- 当前停止线：这一步补的是 imported buffer retained owner 的 registry 退役语义，不代表所有 imported buffer callsite 都已经逐条审完；后续仍可继续看是否还存在 graph 外缓存 raw buffer 但 owner 真相没有同步前移的路径。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*:OffscreenAsyncTest.*'` 72/72 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=400 --log-level=info --log-detail-level=error"` 退出码 0
- 2026-07-16：presentation swapchain image 重建时，现在会主动 `clear()` 掉 `_presentationGraphExecutor`，不再把旧 imported wrapper 留到“下一次 presentation execute 时再顺手 replacement”。此前 `rebuildPresentationImages()` 只清 `_presentationImages` 并重建新的 swapchain `RenderImage`，但持久 presentation executor 的 registry 仍会保留上一次 graph import 的 wrapper/keepalive；这在正常下一帧会被替换掉，可是 replacement 边界并不显式。现在重建前先清 executor，并新增 `RenderGraphCoreTest.ExecutorClearDefersImportedTextureKeepAliveReleaseThroughDeletionQueue`，锁住“executor.clear() 释放 imported texture 时同样走 DDQ，而不是立即掉 owner”。
- 直接收益：presentation 这条 runtime 常驻 graph 的 imported wrapper 生命周期，现在和 swapchain recreate 边界对齐得更明确。后续如果继续查 viewport resize、present target capture 或 shutdown 时的 imported-resource replacement，就不用再把“旧 presentation wrapper 还挂在 executor registry 里”等到下一帧自动替换视作隐含前提。
- 当前停止线：这一步收的是 runtime 常驻 presentation graph executor 的 replacement 边界，不代表所有长期存活 executor 都已经逐个审完；后续仍可继续看 SSAO、postprocess 之外还有没有类似“registry 会最终自愈，但 frame-boundary 没有显式 clear”的点。
- 2026-07-16：Deferred 当前帧的 SSAO / postprocess / bloom debug 输出现在也开始缓存 shared owner snapshot，而不再只留 registry 解析出来的裸 `RenderImage*`。此前 `_currentSSAOOutput`、`_currentPostprocessOutput` 以及 `BloomPostprocessing::_extract/_blur/_compositeImage` 都只是 frame-local raw view；这和已经 owner-aware 的 `DeferredGBufferResources` / `DeferredViewportResources` 不一致，也会让 graph registry replacement / clear 之后的调试输出继续依赖“registry 恰好还没换掉物理资源”的隐含前提。现在 `resolvePreparedResources()` 与 Deferred 主图同步改用 `resolveTextureShared()`，内部继续对外暴露原有 raw getter，但 owner 真相已回收到 stage/pipeline 的当前帧 snapshot。
- 直接收益：postprocess/bloom/ssao 调试输出与主 attachment snapshot 终于采用同一种 ownership 语义。后续继续排查 resize、shutdown 或 graph registry replacement 时，debug/editor 观察面不会再是“主资源有 owner、后处理输出只有裸指针”这一块例外。
- 当前停止线：这一步收的是 Deferred 主线和 postprocess/bloom 内部 prepared output owner，不代表 Forward pipeline 的当前帧输出也已经完全对齐；Forward 仍按计划后置，不把它混进本批。
- 2026-07-16：`RGRenderContext::resolveTexture()` 现在也会像 buffer/attachment helper 一样，把解析到的 `RenderImage` 的 image、image view 以及 imported keepalive 一起 retain 到 command buffer。此前只有 `beginRasterRendering()` 和 `copyTexture()` 这类显式 helper 会调用 `retainResolvedRenderImage()`；如果某个 graph pass 只是 `pass.read(texture)`，然后在 execute callback 里通过 `resolveTexture()` 取出 image view 去更新 descriptor（`PostProcessingStage` 就是当前真实调用点），submit/encode 阶段仍可能晚于这份局部引用的生命周期边界。新增 `RenderGraphCoreTest.ResolveTextureRetainsImportedTextureKeepAliveResources` 后，这条 sampled-read 路径也被锁进 submit-time contract。
- 直接收益：RenderGraph 对 imported texture 的 submit-time 保活不再只覆盖 attachment/copy 路径，纯 sampled-read 的 runtime pass 也能拿到同一条合同。后续继续排查 descriptor/cache 与 graph imported texture 的交界问题时，可以把“resolveTexture 拿到 view 但没 retain”排除掉。
- 当前停止线：这一步补的是 graph execute callback 内部的 texture resolve 保活，不等于所有 graph 外 descriptor cache 都自动安全；像 `LightStage::prepare()` 这类 frame-boundary descriptor 更新，仍然要靠 stage/pipeline 自己持有当前帧 attachment owner，不能误把 graph command-buffer keepalive 当成更上层缓存生命周期的通用解。
- 2026-07-16：补上了 RenderGraph registry 在析构路径上的 deferred-deletion contract。此前 `RenderGraphResourceRegistry` 只有显式 `clear()` 时才会把 texture / owned-buffer 资源通过 `DeferredDeletionQueue` 退休；如果 registry 直接析构（例如 `DeferredRenderPipeline::shutdown()` 里 `_graphExecutor.reset()` 导致成员 registry 跟着析构），这些 graph-owned / imported wrapper 资源会绕过 DDQ 立即释放，和运行期 replacement/clear 路径不一致。现在 registry 析构会统一走 `clear()`，并新增 `RenderGraphCoreTest.ResourceRegistryDestructorDefersImportedKeepAliveReleaseThroughDeletionQueue` 锁住“析构后 retained owner 仍存活，直到 `flushAll()` 才真正释放”的行为。
- 直接收益：shutdown / pipeline switch / future executor lifetime 调整时，registry 不再要求所有调用方都记得先手动 `clear()` 才能拿到 GPU-safe release contract。这样我们在继续审 startup/shutdown consistency 时，可以把“显式 clear 和隐式析构是否一致”从待怀疑项里移掉。
- 当前停止线：这一步补的是 registry 析构与 DDQ 的一致性，不代表所有 graph/runtime 退出路径都已完全证实；后续仍要继续看 pipeline shutdown、resource provider 与更高层 service 在 wait-idle 之后是否还存在类似“手动路径安全、析构路径漏合同”的不对称。
- 2026-07-16：buffer 侧的 registry replacement/prune keepalive contract 现在也补上了对称 core tests。新增 `RenderGraphCoreTest.ResourceRegistryRefreshesImportedBufferKeepAliveWithoutReplacingBuffer` 与 `RenderGraphCoreTest.ResourceRegistryPrunesImportedBufferKeepAliveWhenBufferIsRemoved`，分别锁住两件事：其一，同一 imported buffer handle 在 desc/identity 稳定时只刷新 retained owner、不重建 raw buffer；其二，当 imported buffer 从 graph 中移除时，registry prune 会释放这份 keepalive，而不是把 owner 无界滞留在缓存里。
- 直接收益：这一步没有扩大 runtime 改动面，但把 “imported buffer keepalive 不只在 executor 有效，registry frame-to-frame sync/prune 也能正确更新和释放 owner” 这条 contract 补成了和 texture 侧更对称的证据链。接下来如果再碰 startup/shutdown 或 replacement 相关问题，就能更明确地区分“实现缺口”和“只是之前没被测试锁住”。
- 当前停止线：目前补齐的是 imported buffer 在 registry 中的 keepalive 刷新/移除证据；更广义的 startup/shutdown consistency 仍需继续从 runtime 主链调查，尤其是 graph 退出、pipeline shutdown 与 deferred deletion queue 的交界处。
- 2026-07-16：`PointShadowCullPass` 里最后一个“owner 已存在但 graph import 只拿到裸指针”的 buffer 也已接上显式 keepalive。此前 cull pass 持有 `instanceBuffer` 时只保存 `IBuffer*`，虽然真实 owner 一直在 `PointShadowIndirectRenderer::_perFlight[].instanceBuffer`，但这份 owner 信息在 `bindInstanceBuffer()` 时被丢掉，graph import 只能走 raw path；现在 cull pass 会直接保存这份 `shared_ptr<IBuffer>`，并在 append graph 时把实例 buffer 也作为 retained imported buffer 导入。
- 直接收益：point-shadow compute cull 的四类 imported buffer（instance/frustum/draw-command/visible-instance）现在都走同一条 submit-time keepalive contract，不再只剩实例数据这一个特例依赖“renderer owner 应该还在”的隐式前提。
- 当前停止线：这一步补的是 owner 已清晰存在、但在 pass 边界被降成裸指针的路径。后续如果再遇到 raw `IBuffer*` import，需要先确认 owner 真相是不是同样明确，避免为了统一写法而把真正的所有权问题藏起来。
- 2026-07-16：Deferred 主图里的 frame/light/skinning imported buffer 现在也不再只以裸 `IBuffer*` 进入 graph。`GBufferStage` 新增 shared owner getter，`DeferredRenderPipeline::executeDeferredMainGraph()` 改为把这些 per-flight `shared_ptr<IBuffer>` 连同 `retainedResources` 一起传入 `RGImportedBufferDesc`，因此 Deferred GBuffer / light 主链与前面 shadow 路径的 imported-buffer keepalive contract 已对齐。
- 直接收益：Deferred 默认主链上最核心的 host-written UBO / SSBO 不再只靠 stage 成员“通常会活得足够久”这个隐含前提；graph executor / command buffer 现在可以把这些 owner 显式 retain 到 submit-time 生命周期边界。
- 当前停止线：这一步只补齐了 Deferred 主图里 owner 本就明确存在的 imported buffer。像 point-shadow cull 的 `instanceBuffer` 这类仍只有裸指针输入、暂时没有显式 shared owner 的路径，后续仍需结合上游 owner 结构再决定怎么收口，避免为了统一接口而虚构所有权。
- 2026-07-16：RenderGraph imported buffer 现在也具备了和 imported texture 对齐的 keepalive contract。`RGImportedBufferDesc` 新增 `retainedResources`，executor 在发射 imported buffer barrier 时会把这些 keepalive retain 到 command buffer，`RGRenderContext::resolveBuffer()` 也会在执行期补同样的 retain；另外 point-shadow / directional-shadow 这些 graph 路径里原本以 `shared_ptr<IBuffer>::get()` 导入的 UBO / SSBO / indirect buffers，现在会把 shared owner 一并传进 graph import，而不是只留下裸 `IBuffer*`。配套新增 `RenderGraphCoreTest.ExecutorRetainsImportedBufferKeepAliveResources`，锁住“imported buffer 的 submit-time owner 会随 graph execution 进入 command buffer keepalive”的行为。
- 直接收益：frame/light/skinning、point-shadow indirect/cull 等 imported buffer 不再完全依赖“外层 owner 恰好一直活着”这个隐含前提。graph 对 imported resource 的 submit-time 生命周期契约因此不再只覆盖 texture/image view，buffer 侧也有了同一条 keepalive 通路。
- 当前停止线：这一步补的是 imported buffer keepalive 与几条高价值 runtime import callsite；更广义的 registry replacement / startup-shutdown 一致性仍需继续压实，尤其是那些还只能传裸 `IBuffer*` 而没有显式 owner 的路径。
- 验证结果：
  - `xmake b ya-testing` 通过
  - `ya-testing --gtest_filter='RenderGraphCoreTest.ExecutorRetainsImportedBufferKeepAliveResources:RenderGraphCoreTest.ExecutorSeedsImportedBufferBarrierFromDeclaredInitialState'` 通过
- 2026-07-16：offscreen job 现在会把录制期 command buffer retain 的 keepalive 资源显式转交到 `OffscreenJobResult::retainedResources`，而不是只保活到当前录制结束。此前 graph/imported view 若在 offscreen utility pass 中通过 command buffer retain 才满足 submit-time 生命周期，job 完成后结果对象并不会继续持有这些 owner；这次在 `queueOffscreenJob()` 的成功路径中补上了 retained-resource 转交，并让 `OffscreenTaskService::shutdown()` 在存在 pending fence / submitted jobs 时先等待并 finalize，再销毁 fence 与清空提交列表。配套新增 `OffscreenAsyncTest.QueueOffscreenJobPublishesRecordedKeepAliveResources`，并把原来依赖假 `ICommandBuffer*` 的 queue tests 一并升级为真实 test command buffer。
- 直接收益：offscreen output 不再只是“有一张结果图”，而是把录制期真正依赖的 keepalive 一起带出，shutdown 时也不会跳过最后一批 recorded jobs 的 finalize。后续继续推进 environment preprocess、screenshot copy 或 graph-backed utility output 时，submit-time 生命周期证据会更完整。
- 当前停止线：这一步补的是 offscreen 结果 keepalive 与 shutdown finalize；更广义的 graph registry replacement / startup-shutdown 一致性，以及 imported buffer 的 final-state contract 仍需继续推进。
- 验证结果：
  - `xmake b ya-testing` 通过
  - `ya-testing --gtest_filter='OffscreenAsyncTest.QueueOffscreenJobPublishesRecordedKeepAliveResources:OffscreenAsyncTest.QueueOffscreenJobRecordsAndPublishesSuccessfulTask:OffscreenAsyncTest.QueueOffscreenJobMarksExecutionFailure:OffscreenAsyncTest.CancelledQueuedJobRemainsCancelledWhenQueuedWorkerRuns:OffscreenAsyncTest.FinalizeSubmittedJobsPromotesOnlyRecordedJobs'` 通过
- 2026-07-16：`RenderGraphExecutor` 现在会在 pass 执行完成后统一收口 imported texture 的声明 `finalLayout`。此前 swapchain / presentation 这类 imported image 若最后一次使用落在 transfer 等非 raster 路径，只会被迁到 pass 所需 layout，而不会在 graph 结束后自动回到 import contract；这次新增 `finalizeImportedTextureStates()` 后，executor 会遍历 imported texture，并按声明的 subresource range 追加最终 layout transition。配套新增 `RenderGraphCoreTest.ExecutorRestoresImportedTextureFinalLayoutAfterTransferPass`，锁住“transfer 写入 imported swapchain image 后仍会回到 `PresentSrcKHR`”的行为。
- 直接收益：imported image 的 final-state contract 不再依赖“最后一个 pass 恰好是 raster 且底层 begin/end rendering 会处理 finalLayout”这种偶然路径。startup/runtime 后续若继续把 presentation、copy、offscreen output 等路径迁到 graph，就不会再把 imported final layout 丢在 executor 外部手写 barrier 或隐式 side effect 上。
- 当前停止线：这一步只补齐了 imported texture 的 graph 结束 final layout 收口；imported buffer 仍只有 initial state，registry replacement / shutdown 与 submit-time lifecycle 也还需要继续压实。
- 验证结果：
  - `xmake b ya-testing` 通过
  - `ya-testing --gtest_filter='RenderGraphCoreTest.ExecutorRestoresImportedTextureFinalLayoutAfterTransferPass'` 通过
- 2026-07-16：`IRenderTarget` / `VulkanRenderTarget` / backend `IRender::createRenderTarget()` 已从代码面整体删除。前一批把 `RenderTargetCreateInfo` 脱离 legacy owner 接口并清掉 runtime 假依赖后，重新全局核查确认源码中已经不存在任何 runtime/editor/test 调用面；因此这次直接移除了 `Render/Core/IRenderTarget.h`、Vulkan backend 的 `VulkanRenderTarget.{h,cpp}`，以及 `Render.h`、`VulkanRender.h/.cpp`、`OpenGLRender.h` 上对应的 dead factory API。
- 直接收益：Phase 8 终于不再只是“缩小 `IRenderTarget` 面”，而是把这套已经失去真实调用面的 legacy owner/create API 真删掉了。当前 runtime 对 attachment/image owner 的主路径已经完全建立在显式 `RenderImage` / graph import / attachment snapshot 上，后续剩余工作会更集中到资源生命周期与 graph/runtime 契约本身，而不是继续围绕一个死掉的 render-target abstraction 收尾。
- 当前停止线：虽然 `IRenderTarget` 这层 dead API 已删除，但这并不等于所有 framebuffer compatibility 语义都自然消失；后续仍需继续关注 startup/smoke 暴露的 imported subresource state、final state 与 runtime owner 生命周期问题，避免把“删掉旧抽象”误当成资源模型迁移已经完成。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*:OffscreenAsyncTest.*'` 62/62 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=400 --log-level=info --log-detail-level=error"` 退出码 0，日志未见 `Validation Error|[ERROR]|ASSERT|SIGTRAP|EXC_|stack buffer overflow|vkCreateImageView failed|Fatal|abort|RenderGraph compile failed|VUID`
- 2026-07-16：`RenderTargetCreateInfo` 已从 `IRenderTarget.h` 中拆出为独立头，runtime/editor 侧那些只是为了保存 attachment spec 而被动 include `IRenderTarget.h` 的位置已改为直接依赖 `RenderTargetCreateInfo`；同时仓库内确认没有任何实例化/接线调用面的 `Render/Pipelines/ShadowMapping.{h,cpp}` scaffold 已删除，连带清掉了一批无用的 `IRenderTarget` forward declaration 与 include。
- 直接收益：这一步没有假装“已经删除 RT backend owner”，但把真正的前置清场做实了。现在业务侧描述 viewport / gbuffer attachment 规格已经不再被 legacy owner 接口绑住，`IRenderTarget` 的剩余调用面更真实地收缩到 backend `createRenderTarget()` / `VulkanRenderTarget` compatibility 本体，而不是继续被一堆假依赖和孤立 scaffold 淹没。
- 当前停止线：`IRenderTarget` / `VulkanRenderTarget` 类型本身、backend `createRenderTarget()` 入口以及 `recreateImagesAndFrameBuffer()` 里的 image/view/framebuffer physical owner 逻辑仍然存在；所以下一步应该继续处理 dead API/backend owner 本体，而不是再回头整理 runtime 规格定义。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*:OffscreenAsyncTest.*'` 62/62 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=400 --log-level=info --log-detail-level=error"` 退出码 0，日志未见 `Validation Error|[ERROR]|ASSERT|SIGTRAP|EXC_|stack buffer overflow|vkCreateImageView failed|Fatal|abort|RenderGraph compile failed|VUID`
- 2026-07-16：`RenderingInfo.renderTarget` / Vulkan command-buffer render-target recording path 与 RT Editor 的 `entry.rt` fallback 已删除。调查确认当前仓库中已经没有任何生产者在构造 `RenderingInfo.renderTarget`，也没有任何 RT editor catalog 条目再回填 concrete `IRenderTarget*`；因此 Vulkan command buffer 里那条 `renderTarget -> beginFrame()/buildRenderTargetAttachmentSet()/render-pass-or-dynamic-rendering` 兼容分支，以及 GUI 里依赖 `entry.rt->getCurrent*Texture()` 的 fallback 读取都只是被动残留。
- 直接收益：Phase 8 又少掉了一层“虽然代码还在、但上层已经没人再走”的 compatibility 数据面。现在 runtime/editor 的渲染 attachment 输入统一收口为显式 `RenderAttachmentSet` / attachment snapshot，Vulkan command buffer 不再为了一个无人生产的 `renderTarget` 模式保留第二套 begin/end recording 分支；RT Editor 也不再把 concrete `IRenderTarget` 当兜底真相源。
- 当前停止线：这一步还没有删除 `IRenderTarget` / `VulkanRenderTarget` 类型本身，也没有触及 backend `createRenderTarget()` 和 `recreateImagesAndFrameBuffer()` 里的 physical owner/create 实现；因此剩余工作更明确地收缩为“删掉 dead API/scaffold 或继续拆 backend owner 本体”，而不是继续维护 render-target recording 数据面。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*:OffscreenAsyncTest.*'` 62/62 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=400 --log-level=info --log-detail-level=error"` 退出码 0，日志未见 `Validation Error|[ERROR]|ASSERT|SIGTRAP|EXC_|stack buffer overflow|vkCreateImageView failed|Fatal|abort|RenderGraph compile failed|VUID`
- 2026-07-16：调查 `RenderTargetPool` 后确认它在当前仓库中已经没有任何调用方或初始化入口，只剩孤立的 `RenderTargetPool.{h,cpp}` 自身实现被动参与编译。基于这一事实，本计划把“明确 `RenderTargetPool` 与 graph resource registry 的停止线”收口为：`RenderTargetPool` 不再迁移到新资源模型，直接作为 dead legacy owner 路径删除，而不是继续给一段无人使用的 `IRenderTarget` pool 适配显式 `RenderImage` owner。
- 直接收益：这次不是再做一轮 facade 整理，而是明确消掉了一条原本会误导 agent 继续投入的伪迁移目标。Phase 8 里剩余真正需要处理的 owner/create 职责因此更聚焦到 Vulkan framebuffer compatibility / `VulkanRenderTarget::recreateImagesAndFrameBuffer()` 本身，而不再被一个无调用面的 pool 分散优先级。
- 当前停止线：删除 dead `RenderTargetPool` 之后，`IRenderTarget` 的 image/view/framebuffer 创建职责仍完整保留在 Vulkan compatibility 实现内；所以 Phase 8 离“删除 `IRenderTarget` 的 image/view 创建职责”还差 backend framebuffer 路径本体，而不是差一个更高层的 pool 包装。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*:OffscreenAsyncTest.*'` 62/62 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=400 --log-level=info --log-detail-level=error"` 退出码 0，日志未见 `Validation Error|[ERROR]|ASSERT|SIGTRAP|EXC_|stack buffer overflow|vkCreateImageView failed|Fatal|abort|RenderGraph compile failed|VUID`
- 2026-07-16：Forward viewport 已不再通过 `viewportRT` 这个 legacy `IRenderTarget` bundle 创建和持有 color/depth attachment。`ForwardRenderPipeline` 现在直接按 `_viewportRTSpec` 通过 resource factory 创建显式 `RenderImage` owner，并只为少量兼容消费者保留 `Texture::wrap()` 得到的 depth/color compat 视图；RT Editor 的 Forward Viewport 条目也改成直接消费 attachment snapshot，而不是再把一个 concrete RT 暴露给 GUI 兜底读取。
- 直接收益：Phase 8 又少掉了一个真实的 `IRenderTarget` physical owner 用例，而且这次不是 presentation 外圈，而是 Forward 主 viewport 本身。Forward viewport 的 render pass 录制、当前帧 owner 保活、postprocess 输入和 editor 预览现在都统一回到了显式 `RenderImage` snapshot 语义，`IRenderTarget` 在 runtime 主路径里的 owner 角色进一步缩到 `RenderTargetPool` 和 Vulkan framebuffer compatibility 支线。
- 当前停止线：这一步仍然没有触及 `VulkanRenderTarget::recreateImagesAndFrameBuffer()` 负责 image/view/framebuffer physical owner 的 backend 兼容实现，也还没有定义 `RenderTargetPool` 与 graph registry 的最终停止线；因此 `todo.md` 里“删除 `IRenderTarget` 的 image/view 创建职责”暂时还不能勾掉，只是 Forward viewport 已经先脱离这条链。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*:OffscreenAsyncTest.*'` 62/62 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=400 --log-level=info --log-detail-level=error"` 退出码 0，日志未见 `Validation Error|[ERROR]|ASSERT|SIGTRAP|EXC_|stack buffer overflow|vkCreateImageView failed|Fatal|abort|RenderGraph compile failed|VUID`
- 2026-07-16：presentation 路径已不再通过 `_screenRT` 这个 legacy `IRenderTarget` owner 包装 swapchain image。`RenderRuntime` 现在直接为 swapchain 每个 backbuffer 建立显式 `RenderImage` owner，presentation graph import、editor RT catalog、GUI inspection 和 presentation screenshot 都统一改为消费当前帧 `RenderImage`；`_screenRT` / `_screenRenderPass` 与对应的 `getPresentationTexture()` compat 出口已删除。
- 直接收益：Phase 8 少掉了一个真实的 `IRenderTarget` physical owner 用例，而不是只收 facade 表层。presentation 这条链现在和 deferred viewport/export 一样回到了显式 image owner + current-frame snapshot 语义，后续继续删除 `IRenderTarget` 的 image/view 创建职责时，范围可以更专注地落在 Forward viewport 和 RenderTargetPool，而不必再顾虑 swapchain/presentation 这条最外圈路径。
- 当前停止线：这一步还没有触及 `VulkanRenderTarget::recreateImagesAndFrameBuffer()` 负责创建 attachment image/view/framebuffer 的核心 owner 逻辑；Forward viewport 和 `RenderTargetPool` 仍通过 backend `createRenderTarget()` 获得 legacy owner bundle，所以 `IRenderTarget` 的 image/view 创建职责还没有真正删除，只是 presentation 已经先脱离。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*:OffscreenAsyncTest.*'` 62/62 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=400 --log-level=info --log-detail-level=error"` 退出码 0，日志未见 `Validation Error|[ERROR]|ASSERT|SIGTRAP|EXC_|stack buffer overflow|vkCreateImageView failed|Fatal|abort|RenderGraph compile failed|VUID`
- 2026-07-16：`VulkanRenderTarget` 与 `IFrameBuffer::create()` 内部残留的 `App::get()` 依赖已继续收口到显式 backend 参数。`VulkanRender::createRenderTarget()` 现在把当前 `VulkanRender*` 直接传给 `VulkanRenderTarget`；`VulkanRenderTarget::onInit()` 与 `IFrameBuffer::create()` 则只消费调用方已提供的 render backend，不再自己回看全局 `App` 决定 API 或 renderer。
- 直接收益：Phase 8 的 owner/create 链边界更干净了。`createRenderTarget() -> VulkanRenderTarget -> IFrameBuffer::create()` 这条路径现在已经是纯 backend-owned 调用链，为下一步继续把 image/view/framebuffer physical owner 从 `IRenderTarget` 本体剥离，先清掉了一层全局状态耦合。
- 当前停止线：这一步仍然没有改变 `VulkanRenderTarget::recreateImagesAndFrameBuffer()` 负责分配 attachment image，并通过 framebuffer 派生默认 image view 的事实；也就是说，`IRenderTarget` 的 image/view 创建职责还在，只是创建链不再偷偷依赖 `App::get()`。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*:OffscreenAsyncTest.*'` 62/62 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=400 --log-level=info --log-detail-level=error"` 退出码 0，日志未见 `Validation Error|[ERROR]|ASSERT|SIGTRAP|EXC_|stack buffer overflow|vkCreateImageView failed|Fatal|abort|RenderGraph compile failed|VUID`
- 2026-07-16：obsolete `ya::createRenderTarget()` 全局工厂已删除，render target 创建职责收口到 backend-owned `IRender::createRenderTarget()`。`RenderRuntime` presentation、`ForwardRenderPipeline` viewport rebuild 和 `RenderTargetPool` 现都改由当前 render backend 直接创建 `IRenderTarget`；Vulkan 后端在 `VulkanRender` 内部实例化 `VulkanRenderTarget`，OpenGL 暂以 `UNIMPLEMENTED()` stub 保持编译边界，`IRenderTarget.cpp` 这条 `App::get() -> switch(api)` 的旧全局工厂路径已完全移除。
- 直接收益：render target 创建现在和 buffer/image/view/sampler 一样回到 backend owner 边界，Phase 8 又少了一条“抽象层静态入口偷偷回看全局 App 状态”的 legacy 逃生口。后续继续删除 `IRenderTarget` 的 image/view 创建职责时，可以直接把 replacement/owner 逻辑从 `IRender` 向更小的 runtime bundle 下沉，而不用再先清一轮全局 factory facade。
- 当前停止线：这一步只删除了废弃工厂路径，还没有删除 `IRenderTarget` 自己的 image/view/framebuffer 创建职责；Forward viewport 与 presentation 仍然通过 backend `createRenderTarget()` 拿到 legacy owner bundle，所以 Phase 8 下一优先级仍是把 physical resource owner 从 `IRenderTarget` 本体继续剥离。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*:OffscreenAsyncTest.*'` 62/62 通过
  - `make r t=HelloMaterial r_args="--exit-after-frame=400 --log-level=info --log-detail-level=error"` 退出码 0，日志未见 `Validation Error|[ERROR]|ASSERT|SIGTRAP|EXC_|stack buffer overflow|vkCreateImageView failed|Fatal|abort|RenderGraph compile failed|VUID`
- 2026-07-15：runtime/editor 对 `IRenderTarget` 的“改内部 desc，等 beginRendering 时 flushDirty()/refreshIfNeeded() 被动修复”协议已进一步删除。RT Editor 现在只通过 active pipeline 的 owner-aware format API 改 pipeline-owned spec，不再回退写 `IRenderTarget::set*AttachmentFormat()`；presentation resize 也改为在 swapchain 回调里显式 `recreate()`，不再先 `setExtent()` 再依赖 Vulkan command buffer beginRendering 时兜底刷新。配套地，`IRenderTarget` 上那组 dead dirty helper / dirty reason facade 与 `VulkanCommandBuffer::beginRendering()` 里的 `flushDirty()` 兜底一起删除。
- 直接收益：这一步把“runtime 外部可随时 mutate render target 内部状态，再由 backend 在录制时偷偷修复”的旧协议收掉了。当前剩余的 `IRenderTarget` 语义更接近一个显式 owner + framebuffer bundle，而不是半个 mutable spec 容器；这让后续继续删除 RT 的 image/view 创建职责时，不必再额外顾虑 editor / presentation 仍在依赖 lazy dirty repair。
- 当前停止线：`IRenderTarget` 仍然负责创建并持有 framebuffer/image owner，`createRenderTarget()` / `VulkanRenderTarget::recreateImagesAndFrameBuffer()` 这条 factory/owner 路径还在；本批没有把 presentation/viewport owner 完全替换成更小的 bundle 类型，也还没触及 Forward graph 主链。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*:OffscreenAsyncTest.*'` 62/62 通过
  - `HelloMaterial --exit-after-frame=400 --log-level=info --log-detail-level=error` 退出码 0，日志过滤未见 `Validation Error|[ERROR]|ASSERT|SIGTRAP|EXC_|stack buffer overflow|vkCreateImageView failed|Fatal|abort|RenderGraph compile failed|VUID`
- 2026-07-15：`RenderingInfo` 已从嵌套 `ImageSpec`/外置 clear value 改为 non-owning `RenderAttachmentSet`。`RGRenderContext` 现在会把 renderArea、layerCount、clear/load/store/finalLayout 与 color/depth image view 一起快照成 attachment set；Vulkan manual dynamic rendering 路径直接消费这些 attachment，并在显式 resolve 情况下记录 resolve image/view/mode。Forward viewport pass 也同步切到显式 attachment snapshot，只把 `viewportRT` 暂留为 legacy resource bundle owner。
- 直接收益：Phase 8 终于有了真正可执行的 attachment 数据面，而不是继续围绕 facade 做无行为变化的小重构。submit-time 生命周期仍留在 command buffer retain 机制里，attachment set 自身不持有 owner；这让 Deferred graph、Forward viewport 和 Vulkan dynamic rendering 三条链第一次对齐到同一种 non-owning attachment 契约，同时没有把范围扩大到 render-pass/framebuffer 兼容路径。
- 当前停止线：Vulkan framebuffer/render-pass 路径还没消费 attachment set，`viewportRT` 也还保留 image/view owner 与 compatibility facade 职责；这两项继续留在 Phase 8 后续，而不是在本批里提前做全局 `IRenderTarget` 拆除。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*:OffscreenAsyncTest.*'` 62/62 通过
  - `HelloMaterial --exit-after-frame=400 --log-level=info --log-detail-level=error` 退出码 0，日志过滤未见 `Validation Error|[ERROR]|ASSERT|SIGTRAP|EXC_|stack buffer overflow|vkCreateImageView failed|Fatal|abort|RenderGraph compile failed|VUID`
- 2026-07-15：Vulkan `renderTarget` 兼容分支现在也会先解析成同一种 effective `RenderAttachmentSet`，再分别驱动 render-pass begin info、dynamic-rendering attachment info，以及 begin/end rendering 的 initial/final layout transition。显式 attachment set 路径会校验它与当前 framebuffer snapshot 一致；老的 `renderTarget`-only 调用则按当前 framebuffer + attachment desc 自动补出 non-owning attachment set。
- 直接收益：Phase 8 里 “manual image path 是 attachment set，render-target path 还是旧并行协议” 的分叉被收掉了。现在 Vulkan backend 的两条 graphics beginRendering 录制路径都会消费同一份 attachment 语义，后续继续削减 `IRenderTarget` 时，不必再先改一遍 render-pass / framebuffer 兼容层的数据面。
- 当前停止线：这一步仍然保留 `IRenderTarget` 负责 physical owner、framebuffer 切换与 compatibility begin/end frame；并没有在本批里提前删除 `flushDirty()`、dirty reason 或 factory 路径。下一批应继续围绕这些 owner/facade 职责收敛，而不是回到 attachment helper 层做无行为变化的小拆分。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*:OffscreenAsyncTest.*'` 62/62 通过
  - `HelloMaterial --exit-after-frame=400 --log-level=info --log-detail-level=error` 退出码 0，日志过滤未见 `Validation Error|[ERROR]|ASSERT|SIGTRAP|EXC_|stack buffer overflow|vkCreateImageView failed|Fatal|abort|RenderGraph compile failed|VUID`
- 2026-07-14：Forward viewport 的 extent / attachment format 控制面已开始从 `IRenderTarget` dirty protocol 回收到 pipeline-owned spec。`ForwardRenderPipeline` 新增 `_viewportRTSpec`，viewport resize 和 RT editor color-format 变更现在都会先更新 spec，再在 frame boundary 显式 `recreateViewportRenderTarget()`；`refreshViewportSnapshot()` 也改为直接从 spec 取格式真相，而不是回读 RT desc。
- 直接收益：Forward 不再依赖 `viewportRT->setExtent()/setColorAttachmentFormat()/needsAttachmentRefresh()/refreshIfNeeded()` 这套 legacy 自修复协议来维持 viewport 资源一致性。当前帧 snapshot format、stage pipeline format 和实际 RT replacement 开始重新对齐，这和 Deferred 之前已经走过的收口方向一致。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*'` 45/45 通过
  - `HelloMaterial --exit-after-frame=400 --log-level=warn --log-detail-level=error` 退出码 0，过滤后未见 `Validation Error|[ERROR]|ASSERT|SIGTRAP|EXC_|stack buffer overflow|vkCreateImageView failed|Fatal|abort|AddressSanitizer`
- 2026-07-14：`ShadowMapResources` 不再继续向 Forward / Deferred 暴露 `IRenderTarget` 的 dirty-repair 包装。shadow 资源现在只保留 render target owner、depth image owner 和 sampled view rebuild 职责；Forward 删除了无意义的 `flushShadowResources()`，Deferred 在 shadow 整套 destroy/init 后也不再额外调用 `refreshIfNeeded()`。
- 直接收益：shadow 生命周期边界与当前真实实现重新对齐了。两条 pipeline 的 shadow 刷新本来就是整套 replacement，这一步把 legacy RT “脏了就自修复”的旧协议从 shadow facade 里收掉，后续继续压缩 `IRenderTarget` 职责时，不会再被这层包装重新扩散。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*'` 45/45 通过
  - `HelloMaterial --exit-after-frame=400 --log-level=warn --log-detail-level=error` 退出码 0，过滤后未见 `Validation Error|[ERROR]|ASSERT|SIGTRAP|EXC_|stack buffer overflow|vkCreateImageView failed|Fatal|abort|AddressSanitizer`
- 2026-07-14：editor/presentation screenshot automation 链现在也改为优先消费 `RenderImage*`，不再把 presentation source 当成 `Texture*` 在 automation/request/record 边界上传递。`AppAutomationFrameContext`、`AppScreenshotCapture::{request,recordPresentationCapture}`、`AppFrameLoop` 与 `RenderRuntime` 新增的 `getPresentationImage()` 已统一收口到 presentation color attachment image。
- 直接收益：automation/editor screenshot 这条链的 presentation source 和 viewport/postprocess 主路径终于回到同一种 owner 语义，不再额外依赖 compat `Texture::wrap()` 作为截图输入真相；后续若继续削减 `_screenRT` 的 facade 职责，也不用再先补这一段生命周期桥接。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*'` 45/45 通过
  - `HelloMaterial --exit-after-frame=400 --log-level=warn --log-detail-level=error` 退出码 0，过滤后未见 `Validation Error|[ERROR]|ASSERT|SIGTRAP|EXC_|stack buffer overflow|vkCreateImageView failed|Fatal|abort|AddressSanitizer`
- 2026-07-14：Deferred/Forward 上没有消费者的 concrete RT accessor 已继续删除。`DeferredRenderPipeline::getGBufferRT()`、`DeferredRenderPipeline::getShadowDepthRT()` 和 `ForwardRenderPipeline::getShadowDepthRT()` 这类只暴露 legacy owner、但当前 runtime/debug 路径已不再使用的逃生口已移除。
- 直接收益：这一步不改行为，但继续压缩了 concrete pipeline 直接把 `IRenderTarget` 暴露给外层的面积，减少后续 agent 或新调用点再次绕开 pipeline frame state / debug outputs 的机会。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*'` 45/45 通过
  - `HelloMaterial --exit-after-frame=400 --log-level=warn --log-detail-level=error` 退出码 0，过滤后未见 `Validation Error|[ERROR]|ASSERT|SIGTRAP|EXC_|stack buffer overflow|vkCreateImageView failed|Fatal|abort|AddressSanitizer`
- 2026-07-14：Deferred 的 RT Editor 现在也开始优先消费 pipeline/export 的 attachment format 元数据，而不是直接回读 `_gBufferRT/_viewportRT` 的 attachment desc。`RenderTargetEditorCatalog::Entry` 新增可选 `colorFormats/depthFormat`，Deferred catalog 会用 pipeline-owned spec 填充它们，GUI 仅把 RT 保留给 preview/extent/framebuffer-count 这类兼容展示。
- 直接收益：Deferred 的 editor/debug 路径也开始遵守“pipeline spec 才是真相”的规则，避免把刚收口的 attachment format truth 又从 GUI 层绕回 legacy RT desc；同时 Forward / Presentation / Shadow 仍可继续走默认 RT 回退，不会把这一步扩大成全局 UI 重构。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*'` 45/45 通过
  - `HelloMaterial --exit-after-frame=400 --log-level=warn --log-detail-level=error` 退出码 0，过滤后未见 `Validation Error|[ERROR]|ASSERT|SIGTRAP|EXC_|stack buffer overflow|vkCreateImageView failed|Fatal|abort|AddressSanitizer`
- 2026-07-14：Deferred attachment refresh 主路径现在不再走 `IRenderTarget` 的 dirty/mutation 自修复协议。viewport resize、shared depth format 和 RT editor attachment format 修改在 frame boundary 会直接按 `_gBufferRTSpec/_viewportRTSpec` 显式重建 `_gBufferRT/_viewportRT`，而不是先改 RT 内部 desc、再依赖 `refreshIfNeeded()` 追认。
- 直接收益：Deferred 主流程对 legacy `needsRefresh()/refreshIfNeeded()/set*AttachmentFormat()/setExtent()` 的依赖进一步缩小，pipeline-local spec 和 frame-boundary replacement 开始成为真正的控制面；这比继续做 facade 小收口更接近后续“RT 只剩 owner/replacement compatibility 层”的目标。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*'` 45/45 通过
  - `HelloMaterial --exit-after-frame=400 --log-level=warn --log-detail-level=error` 退出码 0，过滤后未见 `Validation Error|[ERROR]|ASSERT|SIGTRAP|EXC_|stack buffer overflow|vkCreateImageView failed|Fatal|abort|AddressSanitizer`
- 2026-07-14：Deferred 的 attachment specification 现在开始由 pipeline 自己持有，而不是继续散落在 `initRenderTargets()` 内联描述和 `IRenderTarget` 的运行时 mutation 里。`DeferredRenderPipeline` 新增 `_gBufferRTSpec/_viewportRTSpec`，初始化、viewport resize、shared depth format 和 RT editor color-format 修改都会先更新 pipeline-owned spec，再同步到 legacy RT 并在 frame boundary 刷新 snapshot / stage state。
- 直接收益：当前帧 snapshot formats、`getViewportColorFormat()/getViewportDepthFormat()` 与 RT editor 改动终于回到了同一份事实源；之前“RT desc 已改、pipeline snapshot 仍看旧的 `_gBufferSignedLinearFormat/_viewportColorFormat/_sharedDepthFormat`”这类分叉路径被收掉了，也为后续继续把 `_gBufferRT/_viewportRT` 压缩成 owner/replacement facade 留出了更明确的边界。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*'` 45/45 通过
  - `HelloMaterial --exit-after-frame=400 --log-level=warn --log-detail-level=error` 退出码 0，过滤后未见 `Validation Error|[ERROR]|ASSERT|SIGTRAP|EXC_|stack buffer overflow|vkCreateImageView failed|Fatal|abort|AddressSanitizer`
- 2026-07-14：`VulkanImageView` 现在在创建时持久记录自身 `ImageSubresourceRange` 元数据；复用已有 shared subresource view 的 imported graph 资源不再需要在 helper/调用点额外手抄第二份 range。OpenGL command buffer 也同步在 `begin()/reset()` 清理 retained resources，保证跨后端的提交期保活契约一致。
- 直接收益：graph compiler、registry 和 runtime helper 在“已有 image view 直接导入”路径上能稳定看到真实 mip/layer/aspect 范围；同时 retained-resource 生命周期规则不再只在 Vulkan 后端成立。
- 2026-07-14：dynamic rendering attachment 现在开始显式携带 owner token。`RenderingInfo::ImageSpec` 可随 attachment 一起保留 shared `image/imageView` 和额外 retained resources，Vulkan command buffer 在 `beginRendering()` 时统一保活这些 owner；render-target 路径也会把当前 framebuffer 的 `RenderImage` attachments 保活到 submit 完成。
- 直接收益：类似 `MVKAttachmentDescription -> vkQueueSubmit` 这类“record 时合法、submit 时 attachment/view 已失效”的问题，不再只能依赖外层调用者自己记得保活；同时 `validateRenderingImageSpec()` 现在会额外校验 retained owner 与 subresource range 是否和实际 view 一致，崩溃时能更快打到具体 attachment。
- 2026-07-14：尝试移除 Deferred shadow pass 后的全图 depth handoff 时，400 帧 smoke 暴露了新的真实约束：shadow pass 只会写当帧需要的 layer，但 lighting descriptors 仍可能采样更宽的 point-shadow layer 集。未写 layer 若没有被显式 handoff 到 `ShaderReadOnlyOptimal`，validation 会在 `vkQueueSubmit` 报 `VUID-vkCmdDraw-None-09600`，指出 sampled descriptor 命中的 layer 仍是 `Undefined`。
- 当前结论：这条 handoff 还不能直接删除。要彻底移除，至少需要先收紧 shadow descriptor 的实际 layer 覆盖范围，或把 shadow image 的未写子资源初始化/维持到可采样布局，并把这一契约显式纳入 graph/resource-state 模型。
- 2026-07-14：runtime/editor/automation 对 Deferred viewport 主输出的消费链开始脱离 `IRenderTarget -> Texture` 兼容出口。`IRenderPipelineDebugOutputs` 新增 `getViewportOutputImage()`，Deferred 通过 `_currentViewportResources.color` 直接导出 viewport scene color；editor viewport 与 automation screenshot 现在都会优先消费 `RenderImage*`，只有 Forward 或遗留路径缺失时才回退到 `Texture*`。
- 直接收益：`_viewportRT` 不再继续被 runtime 侧默认为“最终 viewport 输出身份”，Deferred viewport color 的 snapshot/export 语义比过去更接近 graph/imported resource 真相；同时 automation/editor 对 compat `Texture::wrap()` 的依赖进一步缩小，为后续继续削减 `_viewportRT` 的 legacy facade 职责留出了更清晰的边界。
- 2026-07-14：Forward viewport snapshot 现在也开始同步导出 `RenderImage*`。`ForwardViewportResources` 除了 compat `Texture*` 之外，会一并缓存 color/depth/resolve attachment 的 `RenderImage*`；`ForwardRenderPipeline::getViewportOutputImage()` 直接返回当前 scene viewport image，旧的每帧赋值 `viewportTexture` 成员已删除。
- 直接收益：automation/editor 获取 active viewport 输出时，不再因为 Forward 缺少 `RenderImage*` 导出而被迫退回 `Texture*`；与此同时 Forward 也少了一份容易与当前 RT snapshot 脱节的 raw texture 状态，继续向“snapshot 才是真相，compat texture 只是 facade”收口。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*'` 45/45 通过
  - `HelloMaterial --exit-after-frame=400 --log-level=warn --log-detail-level=error` 退出码 0，过滤后未见 `Validation Error|[ERROR]|ASSERT|SIGTRAP|EXC_|stack buffer overflow|vkCreateImageView failed|Fatal|abort|AddressSanitizer`
- 2026-07-14：Forward viewport snapshot 继续补齐显式 attachment owner。`ForwardViewportResources` 现会缓存 `color/depth/resolve` 的 shared `RenderImage` owner，并统一 `syncRawViews()` 生成 raw image 指针；这让 Forward 在导出 viewport image 的同时，也把当前帧 attachment 的保活边界一起前移到 pipeline snapshot。
- 直接收益：Forward 不再只是在 RT 还活着时“碰巧能拿到 raw image 指针”，而是显式持有当前帧 viewport attachment owner。后续如果继续削弱 `viewportRT` 的 legacy owner/facade 职责，viewport image/debug/automation 这条链不需要再倒回去补生命周期。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*'` 45/45 通过
  - `HelloMaterial --exit-after-frame=400 --log-level=warn --log-detail-level=error` 退出码 0，过滤后未见 `Validation Error|[ERROR]|ASSERT|SIGTRAP|EXC_|stack buffer overflow|vkCreateImageView failed|Fatal|abort|AddressSanitizer`
- 2026-07-14：non-editor automation viewport 截图链已不再保留 `Texture*` fallback。`AppAutomationFrameContext`、`AppFrameLoop`、`AppScreenshotCapture::request()` 和 `RenderRuntime` 的公共 viewport 接口中，`viewportTexture/getViewportTexture()/getActiveViewportTexture()` 已移除；runtime/editor/automation 现在统一优先消费 `RenderImage*` viewport/postprocess 输出，editor screenshot 仍单独保留 `presentationTexture`。
- 直接收益：这条热路径不再同时维护 `RenderImage*` 与 `Texture*` 两套 viewport 输出契约，Forward/Deferred 既然都已经能稳定导出 viewport image，就不需要再让 automation 为兼容接口兜底。剩余 `Texture*` 主要收缩到 presentation/editor screenshot 与少量 debug depth/compat facade。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*'` 45/45 通过
  - `HelloMaterial --exit-after-frame=400 --log-level=warn --log-detail-level=error` 退出码 0，过滤后未见 `Validation Error|[ERROR]|ASSERT|SIGTRAP|EXC_|stack buffer overflow|vkCreateImageView failed|Fatal|abort|AddressSanitizer`
- 2026-07-14：Deferred attachment snapshot 现在不再在 `beginTick()` 每帧无条件从 `_gBufferRT/_viewportRT` 回读。`_currentGBufferResources/_currentViewportResources` 改为只在初始化和显式 pending refresh / replacement 路径里更新，`beginTick()` 只消费已有 snapshot 并断言 legacy attachment dirty 没有越过 pipeline-local refresh 边界。
- 直接收益：Deferred 的 frame state 更接近“pipeline-local owner/replacement/snapshot”协议，而不是“每帧再向 legacy RT 重新询问当前资源”；后续若继续把 `_gBufferRT/_viewportRT` 收缩成纯 owner/replacement facade，stage/graph 侧已经更少依赖它们作为实时真相来源。
- 2026-07-14：Deferred 对外仍需提供的 compat viewport/depth `Texture*` 现在也开始从 snapshot 派生，而不是再通过 `_viewportRT->getCurrent*Texture()` 回查 framebuffer/RT。pipeline 在 `refreshViewportSnapshot()` 时同步重建 `_viewportTextureCompat/_viewportDepthTextureCompat`，editor fallback、automation fallback 和 debug depth 兼容出口都改为消费这组 snapshot-backed compat texture。
- 直接收益：Deferred 的 compat 输出也开始与 `_currentViewportResources` 保持同一事实源，`_viewportRT` 继续向“只负责 owner/replacement”收缩；即使后续继续削弱 RT facade，高层仍然可以通过同一份 snapshot 维持 `RenderImage*` 主路径和 `Texture*` 兼容路径的一致性。
- 2026-07-14：Deferred pipeline 内部残留的裸 `viewportTexture` 成员已删除，`getViewportTexture()` 直接回退到 `_viewportTextureCompat`；同时 automation 帧上下文只会在 active pipeline 缺失 `viewportImage` 时才再填充 `viewportTexture`。这让 Deferred 的 `Texture*` 输出明确退化为 compat fallback，而不是再和 `RenderImage*` 主路径并行维护两份 viewport 真相。
- 直接收益：Deferred 不再额外保存一份可能与 snapshot 脱节的 raw texture 指针，automation/screenshot 也不会在已经拿到 `RenderImage*` 时继续把 compat `Texture*` 当成同级输入。当前主路径的 viewport 输出语义因此更接近“RenderImage first, Texture fallback only”。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*'` 45/45 通过
  - `HelloMaterial --exit-after-frame=400 --log-level=warn --log-detail-level=error` 退出码 0，过滤后未见 `Validation Error|[ERROR]|ASSERT|SIGTRAP|EXC_|stack buffer overflow|vkCreateImageView failed|Fatal|abort|AddressSanitizer`
- 2026-07-14：Deferred viewport depth snapshot 现在明确声明为“借用 GBuffer shared depth”，而不是继续假装由 `_viewportRT` 自己拥有。`buildDeferredViewportResources()` 改为显式接收 `DeferredGBufferResources`，`setSharedDepthFormat()` 不再修改 `_viewportRT` depth format，shared-depth refresh 也不再触发 viewport RT attachment flush。
- 直接收益：Deferred pipeline 内部的 depth owner 边界与当前实现真相终于对齐了。viewport RT 现在更接近“只拥有 color attachment 的 compat facade”，而 pipeline snapshot 会稳定从 GBuffer depth 继承 depth image 和 depth format，减少 shared-depth 变更时再次把 `_viewportRT` 当成真实 depth owner 的回退路径。
- 2026-07-14：`IRenderPipelineExecution::getViewportRT()` 和 `RenderRuntime::getActiveViewportRT()` 已移除。当前 runtime/debug/editor 主链已经分别走 `appendRenderTargetEditorEntries()`、`getViewportOutputImage()`、`getViewportDepthTexture()` 和 compat `getViewportTexture()`，不再需要通过公共 pipeline 执行接口继续暴露 viewport render target。
- 直接收益：pipeline 公共执行接口少了一条纯 legacy 的 `IRenderTarget` 逃生口，后续继续收口 RT owner / replacement 语义时，runtime 层不会再被旧的 viewport RT 转发链牵回去。
- 2026-07-14：Deferred pending refresh 现在开始显式区分 `GBufferAttachments` 和 `ViewportAttachments`。pipeline 在 `setRenderTargetColorFormat()` 时直接记录“下一帧要刷新哪一侧”，`applyPendingResourceRefreshes()` 不再通过 `needsAttachmentRefresh()` 反查 RT 内部 dirty 状态来决定是否刷新。
- 直接收益：Deferred 主流程对 legacy RT dirty 协议的依赖又缩了一层。RT 仍然负责具体重建，但“刷新目标是谁”已经先回收到 pipeline 自己的 frame-boundary refresh mask，后续继续把 replacement 从 RT 内部状态迁到显式 owner/bundle 时，控制流不需要再反向依赖 RT 自报脏。
- 2026-07-14：Deferred 当前帧 `GBuffer / Viewport` snapshot 现在开始显式保留 attachment owner。`DeferredGBufferResources` / `DeferredViewportResources` 除了原有 raw `RenderImage*` 视图，还会缓存 `shared_ptr<RenderImage>` owner；pipeline 从 `IRenderTarget` / `IFrameBuffer` 刷新 snapshot 时同步保存 shared owner，再派生 raw view 给现有 stage/graph 调用面继续消费。
- 直接收益：Deferred graph import、debug snapshot 和 stage frame state 看到的不再只是“从 RT 临时借来的裸指针”，而是一份由 pipeline 在 frame-boundary 持有的 attachment owner 快照。即使后续继续削弱 RT facade 或推进 replacement，当前帧资源的保活边界也已经先向 pipeline-local truth 靠了一步。
- 2026-07-14：Deferred snapshot 的 attachment formats 也开始直接取自 pipeline 自己的格式选择结果，而不再从 `_gBufferRT/_viewportRT` 的 attachment desc 回读。`refreshGBufferSnapshot()` / `refreshViewportSnapshot()` 现在分别用 `_gBufferSignedLinearFormat`、`LINEAR_FORMAT`、`SHADING_MODEL_FORMAT`、`_viewportColorFormat` 与 `_sharedDepthFormat` 组装当前帧 format snapshot。
- 直接收益：当前帧 snapshot 在“owner + format”两个维度上都更接近 pipeline-local truth，而不是继续把 RT desc 当成运行时事实源。后续若要把 snapshot 构建彻底切到 pipeline-owned attachment bundle，格式侧已经不再被 legacy RT 描述绑定。
- 2026-07-14：修复 imported/offscreen 图像的 compatibility seed 仍按“整张 image 单一 layout”推断的问题。`VulkanImage` 现在会持久记录按 aspect/mip/layer 的 compatibility layout，`ResourceStateTracker` 首次 seed 也会按 subresource 读取该状态。
- 直接收益：environment prefilter 这类“逐个 mip/face 离屏写入，随后整张 cubemap 再被导入采样”的路径，不会再因为 compatibility seed 丢失 mixed subresource state 而漏发 barrier。
- 2026-07-14：Deferred 当前帧 GBuffer / viewport snapshot 已从 `Texture*` 切到 `RenderImage*`。这让 deferred 主链 graph import 与 debug snapshot 直接使用 attachment owner，而不是经由 `Texture::wrap()` 兼容层回读当前附件；postprocess 输入暂时仍保留 `viewportRT -> Texture*` 兼容入口，避免把本次变更扩大成后处理接口重构。
- 2026-07-14：Deferred postprocess graph 输入已继续切到 `RenderImage*` attachment owner。`PostProcessingStage` / `BloomPostprocessing` 现在都支持直接导入 `RenderImage`，Deferred 不再经由 `viewportRT -> Texture*` 兼容输入进入 postprocess；同时 Bloom extract/composite 改为在 pass execute 时从 `RGRenderContext` 解析 scene image view，避免 graph 外捕获输入 view 指针。
- 验证结果：
  - `xmake b HelloMaterial` 通过
  - `xmake b ya-testing` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:OffscreenAsyncTest.*:AppAutomationConfigTest.*:ResourceStateTrackerTest.*'` 56/56 通过
  - `HelloMaterial --exit-after-frame=220 --log-level=warn --log-detail-level=error` 退出码 0，日志未再出现 `Validation Error|ERROR|ASSERT|SIGTRAP|EXC_`
  - `HelloMaterial --exit-after-frame=400 --log-level=warn --log-detail-level=error` 退出码 0，日志未再出现 `Validation Error|ERROR|ASSERT|SIGTRAP|EXC_`

- 2026-07-14：Deferred GBuffer 四个 color attachment、shared depth 与 viewport color 已从 `_gBufferRT/_viewportRT` owner 迁到统一主图的 `ERGResourceLifetime::Persistent` 资源。`RenderGraphResourceRegistry` 现在按 graph desc 负责初始创建、viewport resize 和 editor format change 的 replacement，pipeline snapshot 通过 shared resolve 保留当前 physical resource，并继续向 stage/debug/editor/automation 导出稳定 `RenderImage`。
- 直接收益：Deferred 主链不再依赖 `IRenderTarget` 创建、dirty/recreate 或 framebuffer attachment 回读；GBuffer、shared depth、viewport、SSAO、bloom 与 postprocess output 的 intermediate owner 已统一落在同一个 graph registry。shared depth 也只保留一个逻辑 handle，GBuffer 写入与后续 skybox/overlay depth load 的依赖和 barrier 不再被两个 imported alias 隔断。
- RT Editor catalog 已可直接消费 attachment snapshot（format、extent、owner/image view），Deferred 不再为了 editor preview 保留重复的 `IRenderTarget` owner；Forward/presentation 仍继续使用 legacy RT fallback，未提前扩大 Phase 8 范围。
- postprocess/bloom 增加 graph-handle 输入路径，Deferred viewport color 不再在同一张 graph 中被二次 import；Texture/RenderImage 兼容入口仍保留给 Forward 和独立 execute 路径。
- registry replacement/prune 增加 texture label + handle trace，调查确认 Deferred physical resources 只在初始化和显式 viewport resize 时 replacement；运行中持续 replacement 的 `Presentation.Output` 是独立既有 imported-wrapper 行为，不属于本批。
- 验证结果：
  - `make b t=HelloMaterial` 通过
  - `xmake run ya-testing -- --gtest_filter='RenderGraphCoreTest.*:ResourceStateTrackerTest.*:AppAutomationConfigTest.*:OffscreenAsyncTest.*'` 57/57 通过
  - 默认 Deferred `HelloMaterial --exit-after-frame=400 --log-level=warn --log-detail-level=error` 退出码 0，关键错误过滤为空
  - Deferred viewport resize automation 在 frame 50 应用 `960x540`，frame 220 正常退出，关键错误过滤为空
- Forward switch 调查：frame 200 切换可执行，但当前 Apple M5/Vulkan 基线会暴露 Forward 自身的 skinned descriptor layout、Unlit push constant/GLSL、geometry shader capability 与 shadow 未写 layer validation error。它们在 Forward pipeline 初始化/执行后出现，默认 Deferred 与 resize smoke 均不出现；按当前停止线记录为 Forward 基线问题，不混入本次 Deferred owner 迁移。
- 2026-07-14：Deferred shadow sampling handoff 已从 graph 外 `transitionImageLayoutAuto()` 迁入主图。主图以 full-array `View2DArray` subresource descriptor 导入 shadow depth，并在 Deferred Light pass 声明 sampled read；compiler/state tracker 因此会覆盖 directional reserved layers 与全部 point-light cube layers，同时 registry 保活 graph 创建的 full-array view。
- 直接收益：shadow pass 仍可只写本帧需要的 layer，但 lighting descriptor 可能覆盖的更宽 layer 集会由同一份 graph state plan 统一进入 `ShaderReadOnlyOptimal`，不再依赖 pipeline 手写 barrier。默认 Deferred 400 帧 smoke 退出码 0，未出现此前的 `VUID-vkCmdDraw-None-09600` 或其他 validation/error。
- 2026-07-14：RenderGraph imported buffer descriptor 已补 `initialState`，公共 resource state 增加 Host stage/access 到 Vulkan 映射；executor 首次接触 imported buffer 时会从声明状态 seed barrier，而不是默认从空状态推断。Deferred GBuffer 在 graph declaration 前完成当前 flight 的 CPU upload，并把 frame UBO、light UBO、skinning SSBO 以 `HostWrite -> ShaderRead` 契约导入；GBuffer/Deferred Light pass 分别声明实际读取集合。
- 直接收益：frame/light/skinning descriptor 背后的 buffer 首次成为 graph 可见依赖，而且没有用“未知 -> ShaderRead”的虚假 barrier 掩盖 CPU 写入来源。新增 core test 精确校验 Host/HostWrite 到 AllCommands/ShaderRead 的 barrier，相关测试 58/58 通过，默认 Deferred 400 帧 smoke validation/error 为空。
- 2026-07-15：RenderGraph buffer access 已从复用 texture access 拆为独立 `ERGBufferAccess`，新增 compute `ShaderReadWrite`、`IndirectRead` 与 buffer transfer 状态/usage/dependency 语义。`PointShadowCullPass` 现在持有持久 executor，将 instance/frustum reads、draw-command read-write、visible-instance write，以及后续 indirect/vertex reads 编译为两段 cull 子图；原有三条手工 `bufferMemoryBarrier()` 已删除。
- 直接收益：point-shadow compute -> indirect draw/vertex shader 的 barrier 由 graph compiler/executor 生成，draw-command 的 `StorageBuffer | IndirectBuffer` usage 也会被精确校验；既有 copy pass 也改为显式声明 `TransferSrc/TransferDst`，不再借用 shader read/write。新增 core test 覆盖 compute read-write 到 indirect-read dependency；相关测试 60/60 通过，默认启用 point indirect+cull 的 Editor 配置下 400 帧 smoke 正常退出且无 graph/Vulkan validation error。
- 2026-07-15：Directional shadow 与每个 point-light cube face 的 depth-only raster recording 已改由各自持久 `RenderGraphExecutor` 执行；depth layer view、frame/face UBO、skinning SSBO 以及 indirect draw/visible-instance buffer 都在 pass setup 中显式声明，pass callback 不再手工构造 `RenderingInfo` 或调用 command-buffer begin/end rendering。为此补齐了 `RGRenderContext` 的 depth-only raster 支持及 core test。
- 调查结论：这些 shadow pass 暂时保持独立子图。当前 compiler 以 handle 建依赖，不能识别同一 array image 的 per-layer imported view 与 full-array sampled view alias；因此不能在没有显式依赖/alias 语义的情况下宣称 shadow 已统一并入 Deferred 主图。相关测试 61/61 通过，默认 Editor 400 帧 smoke 正常退出且 graph/Vulkan validation/error 过滤为空。
- 2026-07-15：RenderGraph 新增显式 pass dependency；`ShadowStage`/`BasicShadowMapTechnique` 现在把 directional、optional point cull 与 point face raster pass append 到 Deferred 主图，Deferred Light 显式依赖最后一个 shadow pass。per-layer view 与 full-array sampled view 不再靠插入顺序维持先后，Deferred 路径也不再单独调用 legacy shadow `execute()`。
- 直接收益：Deferred shadow/main/postprocess GPU recording 已由同一主图调度，现阶段无需为单一路径引入通用 imported-view alias 推断。新增 core test 覆盖显式依赖边与拓扑顺序；相关测试 62/62 通过，默认 Editor 400 帧 smoke 正常退出且 graph/Vulkan validation/error 过滤为空。
- 2026-07-15：公共 `ShadowMapResources` 已删除 attachment-owning `IRenderTarget`，改为通过 resource factory 直接持有 cube-compatible depth array image 与派生 views；销毁顺序也固定为先 views、后 image。Deferred/Forward 的 shadow existence/refresh 判断统一改查显式 image owner。
- RT editor 的 shadow 条目同步改为消费显式 depth view/format/extent，depth format 修改通过 owner-aware pipeline API 推迟到安全 refresh 点，不再修改一个不会被 flush 的 legacy RT dirty state。旧的 `IRenderPipeline::setSharedDepthFormat()` facade 与 RenderRuntime 转发已删除。相关测试 62/62 通过，默认 Editor 400 帧 smoke 正常退出且 graph/Vulkan validation/error 过滤为空。

## 代码对账快照

本节基于当前主路径代码抽样复核，用于校正文档对现状的判断，不替代 `todo.md`。

### 资源模型 / Factory

- `IRenderResourceFactory` 已成为 buffer/image/view/sampler 的真实创建入口，buffer 迁移基本完成
- `RenderImage` 已作为中间 GPU image owner 稳定落地，`IImageView` 也已明确为 non-owning image projection
- `IRenderTarget.cpp` 这条全局 render target factory 已删除，`IRenderTarget` 创建职责现已回收到 backend-owned `IRender::createRenderTarget()`
- 但 `Texture.cpp`、`Swapchain.cpp` 等处仍残留 `App::get()` 或 legacy factory 依赖，说明“资源创建不依赖全局应用状态”尚未完成

### Resource State / Graph Core

- `ResourceStateTracker`、`RenderGraphExecutor`、`RenderGraphResourceRegistry` 已不再停留在设计稿，且已有独立 core tests 覆盖 generation handle、imported view range、replacement、executor smoke、render helper、state tracker 等契约
- `RenderGraphExecutor` 已能对 compiled texture/buffer state plan 发射最小 transition/barrier，并可驱动真实 runtime pass
- 但 executor 仍按“遍历 pass 时线性扫描全量 state plans”的最小实现工作，barrier backend 也还没有完全收口所有 legacy/manual 路径

### Deferred 主链

- Deferred 已经不是“少量试点 pass”，而是存在一个统一的 `executeDeferredMainGraph()`，将 GBuffer、SSAO、Deferred Light、Skybox、Scene Overlay、Viewport Overlay、Postprocess 串进同一张 graph
- `SSAOStage`、`BloomPostprocessing`、`PostProcessingStage` 都已改为持久化 `RenderGraphExecutor` + persistent graph texture 的真实 runtime 路径
- GBuffer、shared depth、viewport、SSAO、bloom 与 postprocess output 已由同一个 registry 持有并按 desc replacement；shadow image 的全 layer sampling handoff 也已由 graph state plan 生成，剩余缺口是 frame/light/skinning 与 point-shadow compute/indirect buffer 尚未形成完整 graph 声明

### Forward / RenderTarget

- Forward pipeline 仍以 legacy dynamic rendering 路径为主：`executeViewportPass()` 直接 `beginRendering()/endRendering()`，后处理也仍是 graph stage 包裹在 legacy viewport pass 之后
- `ForwardRenderPipeline` 继续使用 `viewportRT` / shadow render target + pending refresh + `waitIdle()` 来处理 resize / shadow rebuild / attachment format 变化
- 这意味着 Forward 离“graph 主路径”还明显早于 Deferred；`IRenderTarget` 也依旧同时承担 attachment owner、dirty protocol 和 compatibility facade 三种职责

### 外围 GPU 工作流

- `PBRGenerateBrdfLUT`、`EquidistantCylindrical2CubeMap`、`CubeMap2PBRIrradianceMap`、`CubeMap2PBRPrefilteredEnv` 都已接入 graph-backed execute
- environment / skybox 预处理通过 `OffscreenJobState` 在 graph 外排队，但 job result 已显式保活 `RenderImage` 和 retained resources，说明 submit-time 生命周期问题已经被部分压实
- 但 offscreen scheduler 仍是 graph 外系统；`finalizeSubmittedOffscreenJobs()` 也还是“Recorded -> GpuCompleted”的保守简化模型，并未引入更精细的 GPU completion/fence 语义

### Runtime / Automation / Screenshot

- automation config、viewport resize、pipeline switch、shadow resolution 等 smoke 入口已有测试覆盖
- `RenderRuntime` presentation pass 已 graph-backed；`beginFrameCommandBuffer()` 这条旧的 per-frame `waitIdle()` 已经删除，当前剩余全局等待主要落在 pipeline switch、runtime shutdown、scene/mode transition 与 Forward/Deferred 的显式 resource rebuild 边界
- screenshot/readback 已迁到统一 graph copy/readback 工作流；剩余未明确的是 swapchain acquire/present 边界，而不是截图拷贝本身

### 当前最可信的结论

- 计划对 Deferred 主链、graph core、offscreen utility pass 的判断基本可信，且不少地方代码已比旧计划写得更靠前
- 计划对 Forward、RenderTarget、`App::get()` 残留和 runtime/shutdown/resource-refresh 边界仍偏乐观；后续推进应优先把 pipeline switch、shadow/resource rebuild、scene/play-mode teardown 这些仍保留 `waitIdle()` 的真实 owner 边界当作“未完成现实”，而不是继续沿用旧的 per-frame wait 叙事

## Phase 0 基线备注

- Codex 当前 macOS smoke 环境下，`HelloMaterial` 已可在补齐 Vulkan runtime env 后完成 `--exit-after-frame=3` 冒烟并正常退出；启动链上此前的 shadow cube layer 分配崩溃、Bloom/Postprocess/SSAO graph 悬空 handle 和 presentation graph layout/present 错误已被修复
- 近期两类真实生命周期问题已被压实并纳入基线：offscreen cubemap preprocess 的 executor/resource owner 已延长到 job 完成；dynamic rendering depth attachment 改为值语义 `std::optional<ImageSpec>`，避免 graph/helper 路径继续引用栈上或短生命周期 attachment 描述
- 针对异步加载与 submit-time 生命周期问题，当前有效 smoke 基线已提升为 `HelloMaterial --exit-after-frame=400`；短启动 smoke 仅用于发现立即崩溃，不再作为此类变更的唯一验收
- `smoke.viewportResize.{width,height,frame}` 与 `smoke.renderPipeline.{target,frame}` 现已接入 automation config，并在 `AppAutomationConfigTest` 中覆盖解析；运行期动作通过现有 editor pending viewport resize 与 `RenderRuntime::setPendingRenderPipeline()` 路径触发
- smoke 运行现已支持 `--log-level`、`--log-detail-level` 以及 `smoke.log.{level,detailLevel}`；后续 Codex/agent 冒烟默认使用 warn/error 降噪，并先过滤日志/文件再扩大读取范围
- `shadow.resolution` 现已补入 automation overrides，并与已有 `shadow.quality / directionalEnabled / pointLightEnabled / filter ...` 一起通过 `ShadowSettingsConfig` 进入 runtime shadow settings；`AppAutomationConfigTest` 已覆盖解析

## Phase 4 迁移备注

- `RenderImage` 仅组合并拥有 `IImage` 与 default `IImageView`，不承载资产语义、采样器或资源状态
- `RenderingInfo::ImageSpec` 已直接引用 image/view，dynamic rendering attachment 协议不再依赖 `Texture`
- BRDF LUT、Deferred SSAO 与 bloom intermediates 已迁移
- postprocess output 已由 `PostProcessingStage` 以 `RenderImage` 形式持有；剩余 `Texture::wrap()` 兼容层只保留在 pipeline viewport 输出侧，供 editor viewport / screenshot fallback 复用
- shadow sampled views 已由 `ShadowMapResources` 显式拥有；shadow pass 内残留的 `Texture::wrap()` attachment adapter 归入 Phase 8
- screenshot offscreen capture 已不再分配 scratch `Texture`；该链路现在直接从 source image copy 到 readback buffer，仅保留 viewport `Texture*` 作为 fallback 输入源，而不再作为中间 owner
- framebuffer/render-target backend 路径现已直接持有 `RenderImage` attachments；`Texture` 仅在 `IFrameBuffer` 兼容 getter 中按需懒创建，backend attachment 创建与 dynamic rendering 录制已不再直接依赖 `Texture::wrap()`
- `ImageViewCreateInfo` / `ImportedImageDesc` 已开始共享公共 identity/ownership 比较语义：registry 不再私有维护一套 image-view / imported-image 比较逻辑；`ImageViewDescKey` 已落到公共层并用于 imported texture replacement 判定，debug label 不再参与 view identity；`RGImportedTextureDesc` 现已可显式携带 shared `imageView` 与 keepalive resources，并由 registry 在复用物理资源时刷新 retained owner
- `RenderGraphImportUtils` 已收敛 Texture / RenderImage 默认 view imported-desc 组装，Deferred/SSAO/Bloom/Postprocess/BRDF LUT/Presentation graph 不再各自手写 `image + imageView + imported usage/finalLayout`；剩余 face/mip/layer 子资源导入继续保留局部显式 helper，直到子资源 view owner/desc 一并模型化
- imported 子资源路径现已进一步分层：`makeImportedSubresourceTextureDesc()` 同时覆盖“按 range 派生 view”和“复用已有 shared subresource view + 显式 subresource range”两类入口；Deferred directional shadow 与 cubemap utility pass 已迁到公共 helper，新增 `RenderGraphCoreTest.ImportedSubresourceHelperKeepsProvidedViewAndCompileRange` 锁住“registry 复用现成 view 且 compiler 看到正确 subresource range”的契约
- `IImageView` 现已保存自身的 `ImageSubresourceRange` 元数据；shared subresource view 导入可直接复用该 range，避免 helper / 调用点重复抄写第二份 range 描述，当前 deferred directional shadow 已切回“shared image + shared view”简单入口并保持 compile range 正确
- `IImageView` 现已改为仅保存 non-owning `IImage*`；`Texture`、`RenderImage`、shadow/editor runtime state 等显式 owner 继续负责 image 生命周期，新增 `RenderGraphCoreTest.ImageViewDoesNotOwnImageLifetime` 锁住该契约
- offscreen cubemap preprocess 链现已改为 `OffscreenJob -> RenderImage` 中间 owner：`EquidistantCylindrical2CubeMap` / `CubeMap2PBRIrradianceMap` / `CubeMap2PBRPrefilterEnv` 直接写 `RenderImage`，`ResourceResolveSystem` 仅在接管最终 skybox/environment 结果时再 `Texture::wrap()` 成可采样资产语义对象
- OpenGL command buffer 现在也会在 `begin()/reset()` 时清理 `retainedResources`，避免“Vulkan 会释放保活引用、OpenGL 一直累积上一帧 retained owner”的后端行为分叉

## Phase 5 迁移备注

- tracker 首次接触 image 时按 aspect/mip/layer 快照兼容 layout，避免局部 transition 污染未触及 subresource
- `IImage` 已降级为 `getCompatibilityLayout()` seed 语义；`VulkanImage` 不再暴露“当前 layout”接口
- `VulkanImage` compatibility layout 仅作为 tracker 首次接触 image/imported image 时的 seed；尚未表达 GPU 执行完成状态
- `BufferResourceState` / `ImageResourceState` 已作为公共状态载体落地，供 legacy barrier path 与后续 graph compiled state plan 共享
- `ResourceStateTracker` 内部已从裸 layout map 提升为 `ImageResourceState` map；现阶段对外仍保留 layout-oriented 兼容 API
- Vulkan command buffer tracked transition 现已写入最小 `ImageResourceState{stages, access, layout}`，不再只回填 layout
- `ImageLayoutTransition` 现已携带 `oldState/newState`，graph compiled state plan 后续可直接复用 transition 载体
- `EPipelineStage` / `EResourceAccess` 已补齐 color/depth attachment 对应位，避免将 attachment layout 误记为 fragment shader write
- imported swapchain initial/final state 已进入 `ImportedImageDesc`；graph compiled state plan 尚未接入
- image allocation 已禁止隐式 isolate transition；buffer/texture upload command 与 graph compiled state plan 仍待显式化
- legacy 显式 `transitionImageLayout(old,new)` 已接入 tracker 旧状态校验；dynamic rendering render-target begin transition 统一对齐 Vulkan attachment 实际布局

## Phase 6 迁移备注

- `RenderGraph` 最小资源声明层已落地：handle/desc/imported/transient/persistent declaration 先独立存在，不急于立刻接 pass/compiler
- graph handle 采用独立 `RGHandle<Tag>{index,generation}` POD，而不是复用 backend native `Handle<void*>`
- imported texture 直接复用 `ImportedImageDesc`，避免再平行定义一套 Vulkan import 协议
- pass 声明层已落地 `RGPassBuilder`，当前支持 texture/buffer read/write 以及 color/depth attachment write
- compiler 首版按 pass 插入顺序推导写后读/写后写依赖，并输出稳定拓扑序；资源未写先读会在 compile 阶段失败
- `RGPassContext` 已提供按 handle 解析 texture/buffer declaration 的执行期只读入口，pass execute 不必回看 graph 存储细节
- compiler 已补齐最小 usage 校验：texture read/sample、color/depth attachment 和基础 buffer usage 不匹配会在 compile 阶段失败
- `debugDump()` 现可输出 pass 列表、拓扑序、依赖边和 compile issues，便于后续 graph/executor 集成期诊断
- `RenderGraphResourceRegistry` 已能把 transient/persistent texture-buffer 与 imported texture-buffer 解析到最小物理资源 owner；当前不做 aliasing、frame recycle 和 view cache
- `RenderGraphResourceRegistry` 现已补上最小 frame-to-frame replacement 语义：持久化 executor 复用同一 handle 时，若 texture/buffer desc 或 imported contract 变化，会在 `sync()` 中替换物理资源；描述未变时则保持复用
- imported texture contract 已进一步补强：graph import 现在可直接复用外部 shared image view，并显式保活额外 owner；registry 在“不需要 replacement”时也会刷新 imported keepalive，避免 owner 更新被旧 entry 吞掉
- SSAO 已成为第一个 runtime-side `ERGResourceLifetime::Persistent` 落地点：输出 AO 图不再由 `DeferredRenderPipeline` 预先分配 `RenderImage`，而是在 stage graph 中声明为 persistent texture，并在执行后回传给 `LightStage` / debug 视图消费
- Bloom extract / blur ping-pong / composite 与 postprocess output 也已沿同一模式改为 graph persistent texture；descriptor 更新已下沉到 pass execute 回调，避免在 graph execute 前依赖外部 intermediate owner
- `RenderGraphResourceRegistry` 的 owned texture/buffer replacement / prune / clear 现在会优先通过 `DeferredDeletionQueue` 退休旧资源；未初始化删除队列的 core test / tool 场景才会立即释放
- `RenderGraphExecutor` 已起最小执行骨架：compile 校验、registry sync、按拓扑序驱动 pass execute callback；尚未接入 Vulkan barrier/state plan 和 rendering/copy helper
- `RenderGraphExecutor` 的 image transition 已改为直接走 command buffer 的 tracked auto transition，避免 executor 与 Vulkan command buffer 各自维护一份 layout 真相
- `RGRenderContext` 已补最小 helper：color rendering begin/end 与 buffer copy，pass callback 开始可以少直接拼 `RenderingInfo` / `copyBuffer` 样板
- compiled graph 已开始产出最小 texture/buffer required state plan（read/storage/color/depth）；texture plan 已在 executor 中先接入 `ResourceStateTracker -> transitionImageLayout()`，buffer plan 已接入最小 `bufferMemoryBarrier()` 发射，后续仍需与统一 barrier backend 收敛
- 已补最小 clear/copy smoke 测试：graph pass callback 可驱动 `beginRendering/endRendering` 与 `copyBuffer`，用于压实 executor/resource resolve/command buffer 调用链
- `PBRGenerateBrdfLUT` 已作为首个真实 graph-backed utility pass 试点：执行路径改为 build graph -> import output RenderImage -> executor 驱动 draw pass，后续可按同模式迁移 irradiance/prefilter/cubemap conversion
- `PBRGenerateBrdfLUT` 不再回退到手写 dynamic rendering 初始化路径：该路径在 MoltenVK 启动阶段曾触发 attachment 构造崩溃，当前保持 graph-backed execute 作为稳定基线
- `EquidistantCylindrical2CubeMap` 已接入第二个 graph-backed utility pass 试点：graph import 现支持复用现有 shared image 并指定 view desc，单 face 输出 attachment 不再依赖 `Texture::wrap()` 临时 adapter
- `CubeMap2PBRIrradianceMap` 已按同模式接入 graph-backed 执行：input cubemap 与 output face view 都经由 imported graph resource + view desc 进入 executor，utility pass 迁移开始形成可复用模板
- runtime 启动链已额外压实 graph execute 的两个现实约束：延迟执行 pass callback 不允许引用捕获局部 graph handle；swapchain-backed presentation target 必须先同步当前 image index，再按实际 acquired image 录制 presentation pass
- `CubeMap2PBRPrefilteredEnv` 已接入 graph-backed 执行：同一模板已覆盖 mip+face 双层 subresource 输出，说明 imported graph texture + view desc + state plan 已足以承接完整环境贴图 utility pipeline
- `PostProcessingStage::execute()` 已成为首个 runtime-side graph-backed stage cut：保留 bloom 预处理与 `BasicPostprocessing::render()` 内部 draw 逻辑，只将外层 output pass/attachment transition/dynamic rendering 壳切到 graph + executor，验证 graph 已能承接主链路中的单 stage 渐进迁移
- `SSAOStage::execute()` 已切到 graph-backed 执行壳：保留现有 GBuffer descriptor 更新、frame UBO 和 fullscreen draw 逻辑，只将 output attachment/rendering/barrier 交给 graph + executor，作为 Deferred 主链路首个 graph 化 stage 样板
- `BloomPostprocessing::render()` 已切到 graph-backed 子链：extract / blur ping-pong / composite 三段都改为 graph pass，现有 descriptor cache、push constants 和 pipeline 逻辑保持不变，说明 graph 已可承接 runtime 内部多 pass 后处理工作流而不必一次性改写 shader/descriptor 层
- Deferred 主链现已进一步把 bloom/postprocess 并入 pipeline 自己的 graph prepare/execute：`BloomPostprocessing` 与 `PostProcessingStage` 新增 append-to-graph 路径，Deferred 不再为后处理单独起 executor；Forward 兼容 wrapper 暂时保留，等待后续统一 graph 接管时再收口
- `RGRenderContext` 已补最小 `beginRasterRendering(color + optional depth)` helper，并有核心测试覆盖 depth attachment 场景；这一步是后续 viewport/shadow 类 pass graph 化的前置接口补齐
- viewport overlay 录制边界已向 pipeline 内回收：`RenderRuntime` 不再在 `renderWorldFrame()` 里直接插入 `Render2D/UI`，而是通过 `RenderPipelineFrameContext::recordViewportOverlays` 回调交给 pipeline 在 viewport rendering 结束前调用；overlay ownership 现已从 runtime 外层推进到 pipeline 内，便于后续继续收 deferred viewport graph 边界
- Forward/Deferred viewport pass 现已在各自 `tick()` 内闭合完成，`RenderRuntime::renderWorldFrame()` 不再负责额外收尾；`IRenderPipeline` 上的 `hasOpenViewportPass()/endViewportPass()` 旧契约已删除，viewport pass 生命周期正式收口到 pipeline 内部
- Deferred viewport-sized intermediate resources 已开始按单一 frame-boundary 批次刷新：viewport resize 现在会一起完成 `GBuffer RT / Viewport RT / SSAO image / postprocess` 替换和 stage 重绑，不再额外挂一条 SSAO resize 队列；这一步先把 ownership 从分散 pending path 收成统一更新点，后续更容易替换成 graph registry
- Deferred pipeline 的 pending refresh 协议也已继续收口：viewport resize、shared depth format、attachment format 与 shadow resource rebuild 现在共享单一 frame-boundary refresh mask 和批处理入口，不再各自维护一条 applyPending* 分支；后续删除 dirty state 时可以直接围绕这一个入口继续裁剪
- Deferred 对 graph 产物的帧内同步也已开始去 stage-local owner：SSAO 输出现在由 pipeline 的 frame state 统一持有并分发给 light pass / debug view，`SSAOStage` 不再额外缓存一份 graph 结果
- postprocess 主输出也已跟进同一路径：`PostProcessingStage` 不再缓存 graph 主输出，Forward/Deferred pipeline 各自持有当前帧 postprocess image，并负责向 viewport compat 输出、debug output 与 automation/screenshot 链路分发
- editor 主 viewport 也已开始脱离 `Texture::wrap()` 兼容出口：`EditorViewportContext` 现在直接消费 `IImageView*`，Forward/Deferred pipeline 不再为 editor 主视口维护 `_viewportTextureCompat`；剩余 `Texture* viewportTexture` 只保留给 automation screenshot fallback
- Forward pipeline 的 viewport resize / shadow rebuild / viewport color-format 编辑现已对齐到显式 pending refresh：`onViewportResized()` 与 RT editor 只记录请求，实际 resource recreate / snapshot refresh / stage format refresh 统一在 frame boundary 批处理，不再依赖 `refreshDirtyResources()` 每帧轮询
- Deferred `refreshDirtyResources()` 已从每帧无条件 `flushDirty()` 收紧为 attachment-spec 变化时的 fallback 修复；resize 主路径不再依赖 runtime tick 内的隐式自修复，后续可以继续朝“显式 replacement、删除 dirty repair path”推进
- Deferred `SSAOStage` / `LightStage` 已不再订阅 `IRenderTarget::onFramebufferRecreated`；GBuffer/SSAO descriptor invalidation 现改回 pipeline 显式资源替换点统一触发，进一步减少 stage 对 legacy render-target 内部事件的依赖
- Deferred `SSAOStage` / `LightStage` 的 GBuffer 读取路径已从 `IRenderTarget -> FrameBuffer -> Texture` 间接反查切到显式 `DeferredGBufferResources` 输入；这一步先把 attachment dependency 从隐式容器借用改成 pipeline 明确传入的资源绑定，后续更容易替换成 graph imported handles
- Deferred pipeline 自身对 viewport/depth 的即时访问也开始显式化：当前 frame 的 GBuffer / Viewport attachment 已收成 `DeferredGBufferResources` 与 `DeferredViewportResources` 快照，depth copy、viewport postprocess 输入不再临时扒开 render target/framebuffer 读取资源
- RenderGraph 已补最小 texture transfer 语义与 `RGRenderContext::copyTexture()` helper；Deferred depth copy 现已切成 graph-backed copy pass 壳，开始把“手写 barrier + copyImage”路径迁回 graph executor 管理
- Deferred viewport raster 外壳已切入 graph：viewport color/depth attachment、light pass、overlay pass 与 viewport overlay callback 现在由单个 graph-backed raster pass 包裹，postprocess 继续作为后续消费方读取 graph pass 输出
- RenderGraph 已补最小 MRT raster helper，`RGRenderContext::beginRasterRendering()` 现在可绑定多个 color attachment；Deferred GBuffer 外壳已迁到 graph-backed raster pass，`GBufferStage` 保持只负责 draw 录制
- Deferred 自身 stage 的格式刷新路径已开始去 `IRenderTarget` 化：`GBufferStage / LightStage / ViewportOverlayStage` 现改用显式 `DeferredAttachmentFormats`，把“为了拿格式而借整个 render target”收紧成更明确的格式描述输入
- debug overlay 路径的格式刷新也已跟进切到显式 attachment format 描述：`DebugRenderSystem / DebugPrimitives / DebugSkinning` 不再为 pipeline format refresh 依赖 `IRenderTarget`，并复用下沉后的通用 `RenderAttachmentFormats`
- Deferred pipeline 当前帧 snapshot 现同时缓存 `GBuffer / Viewport` 的 attachment resources 与 formats；stage refresh 不再在 resize/dirty repair 路径里零散回查 render target 描述，为后续把 legacy owner 替换成显式 attachment set 先收敛一层状态入口
- Deferred stage setup 也已改为复用 pipeline 持有的 current-frame attachment snapshot：`SSAOStage / LightStage` 初始化与 viewport-sized refresh 不再现查 `IRenderTarget -> FrameBuffer`，stage 输入继续向“只吃显式 frame state”方向收口
- Deferred graph execute 路径已开始直接用 current-frame attachment snapshot 推导 render area / overlay extent；`executeGBufferPass()` 与 `executeViewportPass()` 不再为这些元数据读取 `_gBufferRT/_viewportRT`
- Deferred 启动阶段已补 runtime attachment format fallback：pipeline 会先按后端 `isImageFormatSupported()` 解析 HDR color / viewport color / shared depth / shadow depth 的可创建格式，再初始化 render target 与 stage format refresh，避免在 MoltenVK/portability 环境下因为硬编码 `R16G16B16A16_SFLOAT` 或 `D32_SFLOAT` 直接崩在 `VulkanImage::allocate()`
- shadow 公共资源也开始显式化执行期元数据：`ShadowMapResources` 现在缓存 depth image 与 layer count，Deferred shadow handoff 不再现查 `renderTarget -> framebuffer -> texture`
- common shadow technique/stage 契约也已跟进显式资源输入：`BasicShadowMapTechnique / ShadowStage` 现改吃 `depth image + format + extent` 做 shadow view/pipeline refresh，Forward/Deferred 两条路径都不再通过 `refreshFromRenderTarget()` 反查当前 framebuffer
- shadow pass / debug / graph import 路径都已脱离 `Texture` adapter：directional / point shadow depth attachment、editor preview 与 deferred light graph import 现在统一直接使用 `depth image + image view`
- shadow extent / resolution 读取也开始从 legacy render-target 元数据收口回 `ShadowMapResources`：Forward/Deferred 对 shadow 分辨率、extent 和 technique refresh 的查询已优先复用显式缓存状态
- 兼容期 attachment 读取也开始从 framebuffer owner 下沉到 render-target facade：Deferred/Forward/shadow 公共路径现改用 `IRenderTarget::getCurrent*Texture()` 访问当前 attachment，减少高层对 `getCurFrameBuffer()` 的直接依赖，为后续收敛成 `RenderAttachmentSet` 先铺一层兼容接口
- Forward dirty refresh 也已开始对齐 Deferred 的收口方向：`ForwardRenderPipeline::refreshDirtyResources()` 不再每帧无条件 `flushDirty()` viewport/shadow render target，而是按真实 dirty 状态触发刷新
- shadow 资源 facade 继续补齐显式元数据与最小状态查询：`ShadowMapResources` 现缓存 `depthFormat` 并提供 `isDirty()/hasAttachmentDirty()`，Forward/Deferred 对 shadow technique refresh 和 dirty 判定已减少直接摸内部 render-target 状态
- Deferred attachment dirty repair 已开始收口成显式 helper 边界：`flushGBufferResources/flushViewportResources`、snapshot refresh、stage-state refresh 现分离成独立步骤，viewport resize 与 attachment dirty fallback 共享同一套刷新入口，后续删除 dirty repair path 时不必再拆散现有控制流
- Forward dirty refresh 也已继续向同样的显式 helper 边界收口：viewport/shadow 的 flush 与 stage-state refresh 现在由独立 helper 承接，后续若要把 legacy dirty repair 替换成显式 replacement/refresh，不必再在 `refreshDirtyResources()` 内联拆控制流
- `IRenderTarget` 兼容期 dirty 协议也已开始下沉成最小 facade：新增 `isDirty()/hasAttachmentDirty()/flushIfDirty()`，Forward/Deferred/Shadow facade 已优先走这些 helper，而不是直接读取 `bDirty` 或裸调 `flushDirty()`
- Forward 的 pipeline format refresh 也已开始去 `IRenderTarget` 化：`ForwardViewportStage / LitPasses / UnlitPass / AuxPasses` 现改吃显式 `RenderAttachmentFormats`，把“为了拿格式而借整个 viewport render target”收紧成 pipeline 维护的最小格式 snapshot
- Forward pipeline 自身对 viewport 执行期 attachment 读取也开始显式化：当前 viewport 的 `color/depth/resolve/extents` 已收成 `ForwardViewportResources` snapshot，viewport pass/finalize/postprocess 输入不再临时从 `viewportRT` 现查 attachment 与 extent
- shadow technique 已不再保留 `IRenderTarget` 输入契约：`BasicShadowMapTechnique` 只通过显式 `depth image + format + extent` 刷新派生视图与 pipeline，Forward viewport extent 查询也优先复用 pipeline snapshot，而不是回查 legacy owner
- `ShadowStage` 也已去掉仅作转发的 shadow render-target 持有；pipeline 只在资源替换点显式推送 `ShadowMapResources` 快照，shadow 链路继续从 legacy owner 句柄转向显式 frame state
- 运行时调试/编辑器视图路径也已开始脱离 `FrameBuffer` 细节：presentation、viewport、gbuffer、shadow 调试预览优先走 `IRenderTarget::getCurrent*Texture()` facade，而不是直接扒开当前 framebuffer
- Deferred 调试预览输出已进一步从 legacy owner 转到显式 snapshot：`RenderRuntime` 读取 `DeferredGBufferResources / DeferredViewportResources` 做 editor preview，不再通过 `gBufferRT / viewportRT` 反查 attachment
- shadow debug preview 也已开始与 legacy render target 分层：`IRenderPipelineDebugOutputs` 新增显式 `shadowDepthTexture` 输出，editor preview 不再靠 `shadowDepthRT -> depth texture` 间接拆图
- Forward debug preview 也已向同样方向对齐：shadow cubemap 预览复用显式 `shadowDepthTexture`，viewport depth 预览改读 `ForwardViewportResources` snapshot，而不是在 editor 里回查 `viewportRT`
- `IRenderPipelineDebugOutputs` 已继续补齐显式 preview 输出：新增 `viewportDepthTexture`，让 `RenderRuntimeEditorViewport` 不再依赖具体 `ForwardRenderPipeline` 取 viewport depth
- preview/debug 与 owner 语义的接口边界继续收口：`getShadowDepthRT()` 已从 `IRenderPipelineDebugOutputs` 和 `RenderRuntime/App` 的 preview 转发链移除，只在 concrete pipeline 上保留给 RT editor/catalog 使用
- postprocess output 已进一步收口为 graph persistent texture：`PostProcessingStage` 不再预分配主输出 `RenderImage`，而是在 execute 时由 `RenderGraphResourceRegistry` 按 desc/extent 接管 replacement；stage 内部也不再持有 compat `Texture`
- pipeline/runtime 层已开始暴露显式 `postprocessOutputImage`：`IRenderPipelineDebugOutputs` 与 `RenderRuntime` 现同时提供 `RenderImage*` 输出，把 `Texture*` 兼容链进一步收窄到 pipeline viewport / screenshot fallback 一侧
- automation screenshot 已开始优先消费 `RenderImage*` 的 postprocess 输出：`AppAutomationFrameContext` / `AppScreenshotCapture` 现在先用 `postprocessImage`，仅在缺失时回退 viewport `Texture*`
- runtime 对 deferred concrete owner 的一部分直连也已开始回收：RT editor deferred entries 与 shared depth format 修改现通过 `DeferredRenderPipeline` helper 完成，`RenderRuntime` 不再直接摸 `_gBufferRT/_viewportRT`
- Deferred light fullscreen pass 已迁入 graph：`executeViewportPass()` 现显式 import `GBuffer/AO/shadow/environment` 读取资源并声明 viewport HDR output；overlay 仍保留为后续独立 graph pass 壳，尚未迁移 stage 内部 draw/descriptor 逻辑
- Deferred 当前帧 `GBuffer / Viewport` attachment snapshot 现已直接缓存 `RenderImage*`，graph import 与 editor debug snapshot 不再先经由 `FrameBuffer -> Texture` 兼容层绕回当前附件；viewport/postprocess 的最终 compat `Texture*` 输出仍保留给 screenshot / legacy UI 路径
- Deferred overlay 的 scene 查询也已继续向 setup snapshot 收口：Direction gizmo 现在在 `updateStageFrameInputs()` 里生成 frame input，`ViewportOverlayStage::executeOverlay()` 不再直接查询 scene registry
- forward 侧的 RT editor owner 暴露也已对齐成 pipeline helper：`RenderRuntime` 不再直接用 `getViewportRT()/getShadowDepthRT()` 组 forward catalog entries
- deferred debug snapshot 也已从 runtime 自身的数据拼装回收到 pipeline：`DeferredPipelineDebugViews` 已移动到 deferred 模块，并由 `DeferredRenderPipeline::buildDebugViews()` 统一导出
- Forward viewport extent 的应用点也已开始收口：`applyViewportExtent()` 统一承接 extent 变更与 snapshot 刷新，execute/onViewportResized 不再各自分散维护 `viewportRT` 与 `_viewportResources` 的同步
- legacy dirty repair 的语义也继续往高层收口：`IRenderTarget` 与 `ShadowMapResources` 开始提供 `needsRefresh()/needsAttachmentRefresh()/refreshIfNeeded()` facade，Forward/Deferred dirty refresh 已不再直接暴露 `isDirty()/hasAttachmentDirty()/flushIfDirty()` 调用
- RT editor catalog 的 concrete pipeline 分支也开始回收到公共接口：`RenderTargetEditorCatalog` 已下沉到 common 头，`appendRenderTargetEditorEntries()` 现通过 `IRenderPipeline` 暴露，`RenderRuntime` 不再自行分支调用 forward/deferred 的 catalog helper
- runtime 对 viewport attachment format 的 concrete pipeline 依赖也继续缩减：`IRenderPipelineExecution` 新增 `getViewportColorFormat()/getViewportDepthFormat()`，`Render2D::init()` 已通过 active pipeline 接口读取格式，不再直接引用 forward/deferred 的 static 常量
- editor RT depth-format 调整的 deferred 特判也继续回收到 active pipeline 接口：`setSharedDepthFormat()` 现通过 `IRenderPipelineSettingsUI` 暴露，`RenderRuntime` 与 RT editor GUI 不再保留 `setDeferredSharedDepthFormat()` 这类 concrete helper
- deferred shared-depth 编辑已开始脱离 attachment dirty fallback：`setSharedDepthFormat()` 现在只负责标记 pending refresh，`beginTick()` 会在安全点统一 flush GBuffer/Viewport depth attachment 并刷新 stage state，先把 editor 最常见的 depth 改动迁到显式路径
- deferred color-format 编辑入口也已开始走同样的显式路径：`IRenderPipelineSettingsUI::setRenderTargetColorFormat()` 现由 deferred 实现，RT editor 对 deferred GBuffer/Viewport 的颜色格式修改会先标记 pending，再在 `beginTick()` 安全点统一刷新 attachment / snapshot / stage state，而不是仅依赖 `refreshDirtyResources()` fallback
- postprocess resize 的 stage-local dirty state 也已开始删除：`PostProcessingStage` 不再保留 `_pendingResizeExtent/_bResizePending` 或在 `beginFrame()/execute()` 内隐式申请 resize，Forward/Deferred 现通过显式 `resizeResources(extent)` 在各自安全点触发 replacement

## Phase 7 执行优先级与调查结论

### 近期执行优先级

1. 先处理 Deferred viewport / SSAO / postprocess 的 legacy intermediate owner，推进 graph registry 接管 replacement
2. 再把 Deferred attachment/resource replacement 的残余 dirty state 从 stage/postprocess 侧彻底删除
3. Forward graph、RenderTarget 大拆分、editor extension API 继续后置，除非前两项已经不再阻塞 Deferred 主链完成标准

### 调查结论 / 停止线

- 当前 Deferred `GBuffer / Viewport` 的 attachment spec 变更入口已经基本收敛到 pipeline 内部显式路径：viewport resize、shared depth format、editor color format 都已有 pending refresh 承接；`refreshDirtyResources()` attachment fallback 已删除，并以断言约束残余隐式 mutation
- SSAO 与 postprocess output 现在都已切到 graph persistent/resource-registry replacement 路径；后续更值得推进的是 bloom extract / blur ping-pong / composite 等残余 postprocess intermediates，而不是回到 owner 搬移式小重构
- 额外调查已进一步落地：`RenderGraphResourceRegistry` 现在已有最小 frame-to-frame replacement / lifetime 语义，且 SSAO 已作为首个 runtime-side `ERGResourceLifetime::Persistent` 落地点成立；后续应沿同一模式继续评估 postprocess/bloom，而不是回到 pipeline/stage 间的 owner 搬移
- runtime 中高频 graph 执行点也已开始为后续 registry 生命周期铺路：`RenderGraphResourceRegistry::sync()` 现会 prune 当前 graph 已不再使用的旧 handle，`SSAOStage / PostProcessingStage / BloomPostprocessing` 已改为持久化 `RenderGraphExecutor`，不再每次执行都丢弃 registry 状态
- 进一步调查：当前 runtime 已不再在 `RenderRuntime::beginFrameCommandBuffer()` 里每帧 `waitIdle()`；现阶段更保守的同步边界主要收敛在 `RenderRuntime::applyPendingRenderPipelineSwitch()`、`RenderRuntime::shutdownRuntimeServices()`、`AppLifecycle` 的 scene/play-mode 切换，以及 Forward/Deferred 的显式 shadow/resource rebuild。与此同时，owned resource replacement 已开始接入 `DeferredDeletionQueue`；后续若继续推进“去 waitIdle 化”，应围绕这些仍承担真实 owner 切换的边界逐条审，而不是继续按旧印象假设 runtime 热路径还在每帧整机 idle。
- Deferred pipeline 自己的 graph 壳也已跟进同一策略：GBuffer / Viewport / DepthCopy 不再每帧临时构造 `RenderGraphExecutor`，而是复用 pipeline 持有的 executor，为后续把 imported graph 资源继续收向持久 registry 打基础
- 因此继续追加 facade-only 收口的收益已经明显下降；Phase 7 后续优先做“删除 owner / graph 接管 replacement / 删除残余 dirty state”，不继续堆只改变接口表述的小提交
- 现有 checklist 保持“删除 legacy path 后才勾选”的口径；已有 graph shell 或兼容层不单独视为完成

# Memory Index

**本文件由 `Script/ya_tools/checks/ya_memories_index.py` 生成，不要手改。** 条目内容来自各文件
顶部的 frontmatter（`title` / `triggers` / `domain`）；改记忆内容是改那个文件，
改完跑 `--write` 重新生成本页。门禁用 `--check` 核对两者是否一致。

只有以下情况才读取 memory：

- 当前问题像历史回归或老坑重现
- 需要查之前的调试结论、局部约定、踩坑记录
- 需要决定某个结论该进 skill 还是 memory

`triggers` 写的是**什么时候该读我**，不是内容摘要——用它判断要不要打开这个文件。

一篇 memory 的 frontmatter（生成器 `--check` 逐项核，缺一项门禁就红）：

    ---
    title: 一句话结论，说清这是什么坑
    triggers: 出现什么症状、要改哪块代码时会用到我
    domain: render | gui | build-agent | platform | scene-asset | gameplay | process
    ---

## 渲染

- `./dead_snapshot_channel_survives_empty_input.md` —— **没有生产者的 snapshot 通道能带着整条 pass 活很久：空输入是合法输入**：每帧多一个看起来没事的空 pass、某条 host→FramePacket→pass 的 overlay 通道没人填、或要新增「可选的输入通道」时读这篇；含「先写下生产者是谁」与「兜底链每段都要能回答输入何时缺失」两条判据，以及 resolveViewportExtent 恒不可达的兜底
- `./ibl_visual_regression_baseline.md` —— **IBL 视觉回归要有可复现基线：固定场景/观察物/机位/帧数，短帧 smoke 不算通过**：IBL/skybox/environment prefilter/BRDF LUT 画面不对、日志显示资源 ready 但看起来没修好、要把自动化截图与人工观察对上时读这篇；含 HelloMaterial 的观察基线、固定窗口与布局的跑法、以及四类常见误判
- `./render2d_multi_flush_vertex_overwrite.md` —— **单帧多 flush 会把 host-visible 顶点缓冲写回偏移 0：GUI 只剩最后一个批次**：UI 只显示部分内容（toolbar/列表/canvas 消失而 inspector 还在）、一帧内多次 flush、或要改 QuadRender/FLineRender 的顶点写入与 clip 栈时读这篇；含批内游标模型、先 flush 再改栈的次序与 readback 像素定位法
- `./render_pipeline_spec_extent_is_an_init_seed.md` —— **管线级 RT spec 的 extent 只是 init seed**：GBuffer 的 renderArea 取创建期 seed（`_gBufferRTSpec.extent`）而非 View 自己的 extent → 世界只画进左上角一块（编辑器 viewport 最明显）；含"用 View 图 alpha 通道量出实际被写区域"的定位法，以及 parity/既有不变量都抓不到这类 bug 的原因
- `./rendergraph_import_reuse_wrapper_identity_regression.md` —— **imported 资源的跨帧身份是底层 IImage/IImageView，不是每帧重建的 ImageResource 包装指针**：每帧重复打印 RenderGraph registry replacing texture、imported 纹理（shadow depth/environment cubemap）每帧被重建、DeferredDeletionQueue 每帧固定析构、或要改 isSameImportedTextureDesc/BufferDesc 时读这篇；含包装每帧 clone 的根因与排查顺序
- `./rendergraph_point_shadow_indirect_cull_regression.md` —— **点光阴影 indirect cull 回归是两层：graph usage 契约不一致卡旧帧 + 多职责 host-visible buffer 间歇闪**：开 Point Shadow 的 Indirect Draw/Indirect Cull 后 viewport 间歇闪或「卡在旧帧但 gizmo 还能动」、日志出现 RenderGraph compile failed 且指向 Point Shadow Cull Upload、或要改 imported buffer 的 usage 时读这篇；含与 image layout 问题的分流顺序
- `./rendergraph_same_image_two_imports_no_edge.md` —— **同一张图被 import 两次（逐层写 + 整组读）时渲染图没有依赖边：CSM 远级联读到上一帧**：CSM 只有远处影子在相机运动时抖、快速摇镜半屏闪、2 层不复现 4 层复现；或某个 pass 读的 import 与写它的 pass 用的不是同一个 import 句柄；或注释说“A 必须在 B 之前”但没有 dependsOn/资源边时读这篇；含 --render-graph-trace 判定法与“离线录制会把它藏起来”的原因
- `./scene_derived_work_keyed_by_address.md` —— **派生资源处理器的 work 按 Scene 地址记：切一次场景后 terrain 静默消失**：编辑器切换或重载场景后 terrain 不渲染而 skybox 正常、组件还在但 getTerrainMesh 返回 null、反序列化时 onComponentAdded 先于字段写入触发、或要给 TerrainProcessor/EnvironmentLightingProcessor/GameplayResourceBinding 增删按 Scene 维护的 work 时读这篇；含「work 身份必须是 Scene 实例 id，不是地址」、地址复用的概率性复现配方（一组独立进程的命中率，不是单次截图）、静态路径的像素基线，以及三个处理器共用的 DerivedSceneWorkSet/DerivedCache
- `./terrain_processor_active_pump_regression.md` —— **拆分时丢掉 active 重泵循环：terrain 永远停在 LoadingHeightMap 且不报错**：场景里 TerrainComponent 不渲染且没有任何 terrain 日志、自动化截图永不触发（hasPendingTerrainResolve 恒 true）、或要动 TerrainProcessor/EnvironmentLightingProcessor 的完成路径时读这篇；含「完成信号是回调、回调只入队」的现状与不要把重泵加回去的边界
- `./uninitialized_rect_and_view_rect_contract.md` —— **未初始化的 Rect2D 变成 View 尺寸：编辑器首帧 exit 255 且没有断言文本**：run 后紧接着 run-editor 以 255/SIGTRAP 退出、崩溃落在 RenderGraph::createTexture 的 extent 断言、或要改 View rect 的声明与消费时读这篇；含 Rect2D 默认初始化、describesPixels 与 scheduler 拒绝 0×0 的三处修法，以及 .ips + atos 定位法
- `./vulkan_pipeline_color_attachment_count.md` —— **管线描述里「颜色目标」被写了两遍：blend 附件数必须跟着目标数**：管线描述把颜色目标写了两遍（`colorAttachmentFormats` vs `colorBlendState.attachments`）→ 06055；补了数量又撞 00605（没请求 `independentBlend`，各目标必须逐项相同）；修法 `withColorTargetCount` 派生 + 建管线断言，GL 对这两类不一致是宽容的
- `./vulkan_submit_lifecycle_debug.md` —— **崩溃在 vkQueueSubmit/beginRendering：先按 record/submit/fence 分段查 attachment 与 view 的存活**：崩溃栈落在 vkQueueSubmit、MoltenVK encode、dynamic rendering 或 MVKAttachmentDescription 构造、怀疑 record 时合法但 submit 时失效、或要改 RenderingInfo/ImageSpec 的 owner 时读这篇；含 8 项生命周期专项检查单

## GUI

- `./automation_input_traps.md` —— **自动化输入注入的两个陷阱**：自动化输入注入的两个陷阱——wheel 的 delta 不是像素（每单位 4px，别按事件次数判断）、DragFloat/Combo 行会吃掉 wheel（滚不动≠到顶）；报布局 bug 前先取 content/viewport/maxScroll 三个数
- `./font_cjk_fallback_brightness_regression.md` —— **CJK fallback 只能有一个：多个同脚本 fallback 会让相邻中文字亮度/粗细跳变**：中文出现一个亮一个暗或一个粗一个细、小字缺笔画、字形边缘发虚、或要加字体 fallback 时读这篇；含 CJK trace 定位法（atlasIdx/fallback/page）、「小字走 bitmap、SDF 只给大字号」与 FORCE_AUTOHINT 的判断
- `./gui_lifecycle_teardown_and_first_frame.md` —— **GUI 生命周期三类崩溃：首帧 prep 早于资源存在、负尺寸 rect 溢出 scissor、GPU 资源晚于 VMA 销毁**：首帧报 Render2D pipeline was not prepared、VUID-vkCmdSetScissor-offset-00597 刷屏、退出时 VMA 报 Unfreed dedicated allocations 或 vmaDestroyBuffer 段错误、或要调整 render prep/teardown 顺序时读这篇；含「prep 不能依赖录制期才产生的资源」等三条规则
- `./gui_widget_callback_captures_builder_frame.md` —— **widget 回调捕获构建函数的栈帧**：builder 把 `FSettingsCallbacks` 留在栈上、`changed` 用 `[&callbacks]` 捕获形参引用 → 点击时读已销毁栈帧里的 `std::function`，`__value_func::operator()` 跳 0xa5a5…；callbacks 必须按值收并由 handler 持有；含「为什么 headless 自测一直是绿的」与深栈+涂抹栈的确定性复现配方
- `./pointer_reconcile_reads_live_hardware.md` —— **处理历史事件时读活硬件：pointer reconcile 的 buttonMask 必须随事件采样，不能现场查**：focus-loss/mouse-leave reconcile 用例间歇红、真实操作偶发「焦点丢一下一次点击就失效/双 press 被 cancel」、或要改 reconcilePointerButtons 的 mask 来源时读这篇；含把 heldButtons 采样进事件的修法与两处同族未收口
- `./pointer_session_lost_release.md` —— **丢失的 release 要由框架回收，不能做成断言崩溃**：拖 splitter/dock 几轮后 WidgetTree 断言 button is still down、第一次点击被吃掉、指针在窗口外松开、或要改 pointer session/capture 的结束路径时读这篇；含 repair/cancel/reconcile 三条回收路径与 diagnostic 计数
- `./theme_style_bucket_type_identity.md` —— **release 下 theme 家族查找全部落空：std::type_index 不是跨镜像身份**：release 下 theme 家族查找全部落空（控件拿默认样式）——`UIStyleSet` 按 `std::type_index` 分桶，而 RTTI 跨 dylib 不唯一（arm64 Apple 的 unique 与非 unique 副本永不相等）：同一类型名两个地址、`hash_code()` 一个是指针一个是字符串，只有 `ya::type_index_v` 两边一致；含探针配方与「跨镜像键禁用 typeid」规则
- `./widget_tick_gate_hidden_by_override.md` —— **tick 门被子类 override 藏掉：门归框架且不能是虚函数，否则 behavior 静默不跑**：给控件挂 UITickBehavior/tween 后完全没反应且没有日志、editor tab override tick() 不转发基类、或要动 wantsTick/enableTick/tick 的执行侧时读这篇；含「tree 调虚函数而基类实现还要做事」的通用形状（onPointerEnter/Leave 是第二处）

## 构建与 agent 工具链

- `./control_instance_lifecycle.md` —— **驱动引擎的入口不拥有实例生命周期，实例就会堆积：发现、停止、deadline 必须归同一个入口**：agent 要自动化/MCP/截图时各自起 ya-runtime、同 project 出现多个实例抢端口、control status 里出现不认识的 pid、或新增「启动引擎的脚本」之前读这篇；含 InstanceRegistry/ProcessLock 的职责划分与「记录用普通文件、锁文件才独占」的平台约束
- `./define_change_does_invalidate_dependents.md` —— **改 add_defines（含 interface）会正确触发重编，不需要 xmake c；此前「不触发」的结论是误读**：怀疑改了宏注入但 object 没重编；看到 `.o.d` 里还是旧 `-D` 值就断定构建系统没失效；想靠 `xmake c`、删 build 目录或写版本宏来解决「构建成功还是旧二进制」；要验证某次 define 改动是否真的进了编译命令
- `./ignore_rule_swallows_source_files.md` —— **未锚定的 `.gitignore` 规则会静默吞掉源码文件**：`.gitignore` 的裸前缀目录规则（`build*`）在大小写不敏感文件系统（macOS `core.ignorecase`）上把 `BuildFoo.cpp`、`BuilderBase.h` 一起忽略——文件在盘上、构建能编到、`git status` 却看不见，提交静默漏掉；含 `git check-ignore -v` 探针矩阵与「目录规则要锚定或带尾斜杠」的约定
- `./legacy_test_target_break_after_module_move.md` —— **模块迁移后遗留测试 target 会先坏：改 API 或收敛类型时必须同步 grep 测试目录**：全量构建突然报某测试 target 编译失败而错误与当前改动无关（include 失效、符号已删、枚举收紧、字段转 protected）、或要判定该迁移还是该改 API 时读这篇；含六种历史形态与不顺手删测试的约定
- `./module_split_sed_regression.md` —— **按 sed 行号删代码块会误删函数：编译链接全过，运行却跳到 0x0**：模块拆分或大块删除后运行时 frame #0 落在 0x0、栈损坏、ASan 下却不复现、或要批量删代码时读这篇；含用文本锚点删除、删后核对函数清单、以及用 nm 查意外 undefined 成员函数的手法
- `./parallel_worker_amend_on_shared_branch.md` —— **共享分支上 amend 会打到别人的提交：先核对 HEAD 仍是自己那笔再动手**：多 worker 共用同一工作区/分支同时提交、准备用 git commit --amend 或 git add 时读这篇；含 2026-10-12 事故形态与「同一时刻只允许一个 worker 提交」的规则
- `./submodule_worktree_core_worktree_stale.md` —— **子模块 core.worktree 被写成 lane 相对路径 → main 的 git 全挂**：旧 lane（共享模块仓 + linked worktree）里 `git status` 直接 fatal `cannot chdir to '../../../../../../../../<lane>/...'`；写入者是 git 自己（lane 里 `./ya cfg` 的 `submodule update` 先把它清成 unset，下一次 `worktree add` 按 worktree admin dir 的深度补写 8 个 `..`），`<unset>` 无害、8 个 `..` 致命；新布局每个 checkout 自带模块仓、不会再出现，遇到旧 lane 用 `repair --path` 换成独立模块仓
- `./unity_build_duplicate_private_symbol.md` —— **重排 unity 批次会暴露平铺时被掩盖的重复私有符号**：纯文件搬迁或重新分组后 target 直接报重复定义（同一 unity TU 里两个同名私有符号）、或要批量 rename + 重排目录时读这篇；含抽私有头而不是加命名空间糊过去的修法

## 平台与 ABI

- `./windows_dll_boundary.md` —— **Windows DLL boundary：有状态 runtime 必须有唯一 owner，链接能过不等于状态安全**：Windows 下编译通过但运行时行为异常（ImGui GImGui == 0、反射注册表查不到类型、编辑器面板空白、跨模块回调失效）、或要决定第三方库 static/shared、导出符号与单例入口时读这篇；含 ImGui/reflects-core 两类落地案例与 10 条排查 checklist
- `./windows_msvc_compile_portability.md` —— **macOS/Clang 绿、切到 MSVC 全量构建失败：可移植性故障清单**：切到 Windows/MSVC 后出现 C1083/C7560/LNK2019/LNK2001/C4099、或要新写测试、加导出、用预处理器宏时读这篇；含 POSIX 头与 getpid、designated initializer 顺序、ENGINE_API 导出、class/struct 前向声明、/Zc:preprocessor 被 auto-ignore 丢弃六类实例

## 场景与资产

- `./component_created_without_owner.md` —— **组件创建必须带上 owner：类型擦除的 emplace 路径会让 owner 留下 nullptr**：载入场景后相机预览与视锥线框停在世界原点而 mesh 正常、运行时新建组件正常但存档载入的不对、或要新增/改组件 emplace 路径时读这篇；含四条 funnel 的交接口与「先枚举所有 emplace 路径再问它知不知道 owner」的定位法
- `./derived_visual_on_host_component_slot.md` —— **派生视觉别占宿主组件槽：生成物必须是子 entity + ManagedChildComponent**：要给相机或实体加派生视觉（gizmo 机身、装饰几何）、场景 json 被生成物污染、序列化/克隆/拾取/阴影各写一份特例、或宿主自己的 mesh 槽被占掉时读这篇；含五处散落特例的原因与 ERenderFeature 可见性分组的正解
- `./reflected_transform_write_bypasses_child_dirty.md` —— **反射直写字段绕过 setter：子节点 world matrix 会陈旧**：换宿主位置后 companion 子实体留在原地、mesh 与 gizmo 线框对不上、或新增任何直写 TransformComponent 字段的写者（Inspector/undo/反序列化/脚本）时读这篇；含 updateNodeTree 与 onPostSerialize 两处互补修法
- `./scenemanager_on_scene_destroy_alias_bug.md` —— **销毁场景要先广播再释放：保活强引用，否则 onSceneDestroy 会静默拿到 nullptr**：onSceneDestroy 监听从未触发、PIE Stop 崩溃在 entt fast_mod/dense_map、或要改 SceneManager 的 destroy/activate 广播时读这篇；含 activeScene 别名引用根因、keep-alive 修法与测试护栏
- `./structural_undo_component_add_remove.md` —— **组件增删进 undo：结构变更与字段值编辑不是一类事**：组件增删进 undo——结构变更 = 反射快照 + 重放（走创建/移除 funnel，别用「删了再重加」），多选一条命令，命令只存实体 UUID，UI 靠 `notifyHierarchyChanged` 重建 section；含「`undo()` 返回值不是「场景变了」」等测试判据

## 玩法与脚本

- `./script_module_registration_order.md` —— **声明式脚本模块：注册顺序吃掉模块表**：声明式脚本模块注册受延迟反射队列影响——某类型未被先 flush 过就整块缺席（locale 消失、Lua 里 nil）；含复现配方、不变量落在注册处的修法、以及空表必须告警

## 工程过程

- `./app_teardown_order_and_instance_lock.md` —— **启动/退出崩溃：App teardown 只有 quit() 一条有序路径，模块固定为 stop → App 析构 → unload**：init 中途抛异常后进程以 139/133 退出并留 .ips（栈落在 ~App、SDL_DestroyWindow、detachModules）、editor onStop 读到悬垂 App*、或要调整 ModuleManager/App 的析构与卸载顺序时读这篇；含三处根因、「unloadAll 不能早于 App 析构」的反向错误与从 .ips faultingThread 反查的入口
- `./coverage_green_needs_a_driver_in_suite.md` —— **「绿」要有套件内的驱动支撑：排除清单会腐烂，矩阵会谎报**：能力矩阵记 done、驱动却躺在 e2e 套件的排除清单里 → 「绿」没有回归保护；含排除清单会腐烂的两个实例（退出码被包装器吞掉、排除理由与代码现状脱节）与「证据 = 套件内驱动 + 最近一次全量数字」的判据
- `./fixed_tap_counts_make_e2e_flaky.md` —— **按固定次数按键的 e2e 一定会间歇红：改成按可观测状态推进**：按固定次数按键（`tap` 两下打开页面）的 e2e 一定间歇红——页面 visible 早于正文、空正文上再按会推进/关页；改成按可观测状态推进，并附「间歇红是产品回归还是驱动时序」的判定
- `./green_gates_hide_parallel_wheels_and_fake_seams.md` —— **黑盒门禁全绿掩盖重复造轮子、伪扩展点与平行微反射（356b7acfe 反例）**：实现或 review 导入器、解码器、文档 schema、材质 family、Derived/manifest 序列化、GameEditor/GUI 面板，或发现新代码手写 JSON 字段表/魔数探测/占位资源/类型 if-else 分支/把 UI builder 拆成原始 share()+逐步 attach 时读这篇
- `./stale_test_assertions_after_contract_change.md` —— **测试里的红不都是回归：断言过期要改断言，不是改框架**：全量测试一批红但构建通过、用例能编过却断言已变掉的契约（engine.panel 拆成 engine.border、剪贴板作用域、默认参数翻转、EXPECT_EXIT 加线程）、或门禁期望文件比树结构旧时读这篇；含三类归属判据与 SDL minimized 标志残留坑

# Memory Index

**本文件由 `Script/ya_tools/checks/ya_memories_index.py` 生成，不要手改。** 条目内容来自各文件
顶部的 frontmatter（`title` / `triggers` / `domain`）；改记忆内容是改那个文件，
改完跑 `--write` 重新生成本页。门禁用 `--check` 核对两者是否一致。

只有以下情况才读取 memory：

- 当前问题像历史回归或老坑重现
- 需要查之前的调试结论、局部约定、踩坑记录
- 需要决定某个结论该进 skill 还是 memory

`triggers` 写的是**什么时候该读我**，不是内容摘要——用它判断要不要打开这个文件。

## 渲染

- `./render_pipeline_spec_extent_is_an_init_seed.md` —— **管线级 RT spec 的 extent 只是 init seed**：GBuffer 的 renderArea 取创建期 seed（`_gBufferRTSpec.extent`）而非 View 自己的 extent → 世界只画进左上角一块（编辑器 viewport 最明显）；含"用 View 图 alpha 通道量出实际被写区域"的定位法，以及 parity/既有不变量都抓不到这类 bug 的原因
- `./vulkan_pipeline_color_attachment_count.md` —— **管线描述里「颜色目标」被写了两遍：blend 附件数必须跟着目标数**：管线描述把颜色目标写了两遍（`colorAttachmentFormats` vs `colorBlendState.attachments`）→ 06055；补了数量又撞 00605（没请求 `independentBlend`，各目标必须逐项相同）；修法 `withColorTargetCount` 派生 + 建管线断言，GL 对这两类不一致是宽容的

## GUI

- `./automation_input_traps.md` —— **自动化输入注入的两个陷阱**：自动化输入注入的两个陷阱——wheel 的 delta 不是像素（每单位 4px，别按事件次数判断）、DragFloat/Combo 行会吃掉 wheel（滚不动≠到顶）；报布局 bug 前先取 content/viewport/maxScroll 三个数
- `./gui_widget_callback_captures_builder_frame.md` —— **widget 回调捕获构建函数的栈帧**：builder 把 `FSettingsCallbacks` 留在栈上、`changed` 用 `[&callbacks]` 捕获形参引用 → 点击时读已销毁栈帧里的 `std::function`，`__value_func::operator()` 跳 0xa5a5…；callbacks 必须按值收并由 handler 持有；含「为什么 headless 自测一直是绿的」与深栈+涂抹栈的确定性复现配方
- `./theme_style_bucket_type_identity.md` —— **release 下 theme 家族查找全部落空：std::type_index 不是跨镜像身份**：release 下 theme 家族查找全部落空（控件拿默认样式）——`UIStyleSet` 按 `std::type_index` 分桶，而 RTTI 跨 dylib 不唯一（arm64 Apple 的 unique 与非 unique 副本永不相等）：同一类型名两个地址、`hash_code()` 一个是指针一个是字符串，只有 `ya::type_index_v` 两边一致；含探针配方与「跨镜像键禁用 typeid」规则

## 构建与 agent 工具链

- `./ignore_rule_swallows_source_files.md` —— **未锚定的 `.gitignore` 规则会静默吞掉源码文件**：`.gitignore` 的裸前缀目录规则（`build*`）在大小写不敏感文件系统（macOS `core.ignorecase`）上把 `BuildFoo.cpp`、`BuilderBase.h` 一起忽略——文件在盘上、构建能编到、`git status` 却看不见，提交静默漏掉；含 `git check-ignore -v` 探针矩阵与「目录规则要锚定或带尾斜杠」的约定
- `./submodule_worktree_core_worktree_stale.md` —— **子模块 core.worktree 被写成 lane 相对路径 → main 的 git 全挂**：main 里 `git status` 直接 fatal `cannot chdir to '../../../../../../../../<lane>/...'`——写入者是 git 自己（lane 里 `./ya cfg` 的 `submodule update` 先把它清成 unset，下一次 `worktree add` 按 worktree admin dir 的深度补写 8 个 `..`），`<unset>` 无害、8 个 `..` 致命；修法 `ya_worktree.py normalize`（只改 config），坏仓库里连 `git config --file --get` 都会死在同一个 chdir 上（要直接读文件/把 cwd 放仓库外），`selftest` 复现整条链路

## 场景与资产

- `./structural_undo_component_add_remove.md` —— **组件增删进 undo：结构变更与字段值编辑不是一类事**：组件增删进 undo——结构变更 = 反射快照 + 重放（走创建/移除 funnel，别用「删了再重加」），多选一条命令，命令只存实体 UUID，UI 靠 `notifyHierarchyChanged` 重建 section；含「`undo()` 返回值不是「场景变了」」等测试判据

## 玩法与脚本

- `./script_module_registration_order.md` —— **声明式脚本模块：注册顺序吃掉模块表**：声明式脚本模块注册受延迟反射队列影响——某类型未被先 flush 过就整块缺席（locale 消失、Lua 里 nil）；含复现配方、不变量落在注册处的修法、以及空表必须告警

## 工程过程

- `./animation_system_debug.md` —— **animation_system_debug.md**
- `./app_teardown_order_and_instance_lock.md` —— **app_teardown_order_and_instance_lock.md**
- `./component_created_without_owner.md` —— **component_created_without_owner.md**
- `./control_instance_lifecycle.md` —— **control_instance_lifecycle.md**
- `./coverage_green_needs_a_driver_in_suite.md` —— **「绿」要有套件内的驱动支撑：排除清单会腐烂，矩阵会谎报**：能力矩阵记 done、驱动却躺在 e2e 套件的排除清单里 → 「绿」没有回归保护；含排除清单会腐烂的两个实例（退出码被包装器吞掉、排除理由与代码现状脱节）与「证据 = 套件内驱动 + 最近一次全量数字」的判据
- `./dead_snapshot_channel_survives_empty_input.md` —— **dead_snapshot_channel_survives_empty_input.md**
- `./derived_visual_on_host_component_slot.md` —— **derived_visual_on_host_component_slot.md**
- `./fixed_tap_counts_make_e2e_flaky.md` —— **按固定次数按键的 e2e 一定会间歇红：改成按可观测状态推进**：按固定次数按键（`tap` 两下打开页面）的 e2e 一定间歇红——页面 visible 早于正文、空正文上再按会推进/关页；改成按可观测状态推进，并附「间歇红是产品回归还是驱动时序」的判定
- `./font_cjk_fallback_brightness_regression.md` —— **font_cjk_fallback_brightness_regression.md**
- `./gui_lifecycle_teardown_and_first_frame.md` —— **gui_lifecycle_teardown_and_first_frame.md**
- `./ibl_visual_regression_baseline.md` —— **ibl_visual_regression_baseline.md**
- `./legacy_test_target_break_after_module_move.md` —— **legacy_test_target_break_after_module_move.md**
- `./module_split_sed_regression.md` —— **module_split_sed_regression.md**
- `./parallel_worker_amend_on_shared_branch.md` —— **parallel_worker_amend_on_shared_branch.md**
- `./pointer_reconcile_reads_live_hardware.md` —— **pointer_reconcile_reads_live_hardware.md**
- `./pointer_session_lost_release.md` —— **pointer_session_lost_release.md**
- `./reflected_transform_write_bypasses_child_dirty.md` —— **reflected_transform_write_bypasses_child_dirty.md**
- `./render2d_multi_flush_vertex_overwrite.md` —— **render2d_multi_flush_vertex_overwrite.md**
- `./rendergraph_import_reuse_wrapper_identity_regression.md` —— **rendergraph_import_reuse_wrapper_identity_regression.md**
- `./rendergraph_point_shadow_indirect_cull_regression.md` —— **rendergraph_point_shadow_indirect_cull_regression.md**
- `./scenemanager_on_scene_destroy_alias_bug.md` —— **scenemanager_on_scene_destroy_alias_bug.md**
- `./stale_test_assertions_after_contract_change.md` —— **stale_test_assertions_after_contract_change.md**
- `./terrain_processor_active_pump_regression.md` —— **terrain_processor_active_pump_regression.md**
- `./uninitialized_rect_and_view_rect_contract.md` —— **uninitialized_rect_and_view_rect_contract.md**
- `./unity_build_duplicate_private_symbol.md` —— **unity_build_duplicate_private_symbol.md**
- `./vulkan_submit_lifecycle_debug.md` —— **vulkan_submit_lifecycle_debug.md**
- `./widget_tick_gate_hidden_by_override.md` —— **widget_tick_gate_hidden_by_override.md**
- `./windows_dll_boundary.md` —— **windows_dll_boundary.md**
- `./windows_msvc_compile_portability.md` —— **windows_msvc_compile_portability.md**

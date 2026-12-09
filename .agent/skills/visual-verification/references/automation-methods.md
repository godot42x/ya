# 原生自动化方法目录

`./ya control call --method <名> '<json>'` 能直接调的**原生方法**清单。写这份目录的理由很直接：
引擎不发布原生方法清单（MCP 的 `tools/list` 只有脚本命令），过去只能读
`Engine/Source/Applications/GameRuntime/Automation/AppAutomationControlService.cpp` 才知道有什么，
一次验证任务里同一个文件被读四遍。

两个命名空间的区别（`--method` 与默认脚本命令）见
[launch-modes](../../ya-build/references/launch-modes.md)，这里只列方法本身。

**这份目录是源码的镜像，会被机械校验**：`./ya lint --only agent-symbol-refs` 把这里的方法名、
`debug.*` 键与 `AppAutomationControlService.cpp` 的实际注册逐条比对，改名、删除或不写全名都会判红。
所以移动方法表的那一次改动就要同步这里；反过来，读到一条已经对不上的条目（引擎已经改了而这里没跟），
当轮同步，不要留着过期的指向——被信任的错目录比没有目录更坏。

## 相机与视图

| 方法 | 参数 | 说明 |
| --- | --- | --- |
| `set_editor_camera` | `{"look_at":[x,y,z],"distance":fn,"height_offset":fn}` 或 `{"position":[..],"rotation":[..]}`，可选 `"fov":deg`；也可只传 `{"fov":deg}` | 编辑器自由相机。**夹具截图必须用它定机位**，不要靠手拖。正交投影下 fov 仍是天空盒参考角。**editor-only**：game 实例上调会报 `editor automation control is unavailable` |
| `set_editor_projection` | `{"mode":"orthographic"\|"perspective"}`，可选 `"near_clip": 米` | 编辑器正交/透视；`near_clip` 是正交视图从相机往前多少米开始画，用来裁掉挡在画布和相机之间的几何 |
| `set_editor_gizmos_visible` | `{"visible":bool}` | 关掉选择框/坐标轴；对比图里不该有 gizmo |
| `get_world_view_state` | 无 | `is_stopped/is_runtime/is_paused`、`camera_pos`、`render_resolution`、`rendered_viewport_extent`、`frame_index`、`ortho_near_clip`、`camera_projection_z` |

## 截图

| 方法 | 参数 | 说明 |
| --- | --- | --- |
| `capture_screenshot` | `{"path":"/tmp/a.png","target":"viewport"\|"presentation","warmup_frames":N}` | 默认 60 帧预热；IBL/TAA 场景要调大。**同一状态连拍两次必须逐像素相同** |
| `capture_render_target` | `{"name":"<target>","path":"/tmp/a.png"}` | 直接拷中间目标，绕开合成/色调映射/UI。判"这个 pass 输出了什么"用它 |

## 场景内对象

| 方法 | 参数 | 说明 |
| --- | --- | --- |
| `select_entity` | `{"name":"<entity>"}` 或 `{"uuid":N}` | 返回 `uuid`；配合 `debug.normals.onlySelected` 做单对象对照 |
| `entity_set_mesh_visible` | `{"id":N,"visible":bool}` | 只隐藏某个 mesh，不删实体 |

## 渲染与调试开关

| 方法 | 参数 | 说明 |
| --- | --- | --- |
| `set_debug_view_option` | `{"key":"debug.normals.lengthScale","value":0.05}` | **进程内立即生效**（落文档 + 重载快照 + 请求应用），调试视图 A/B 的唯一正确通道 |
| `set_editor_config_value` | `{"key":"<runtime 键>","value":...}` | **只写存档文件**，编辑器只在启动时读一次。用它做"进程内 A/B"会得到两张 md5 相同的图 |
| `set_render_setting` | `{"key":...,"value":...}` | 普通渲染设置，走"重载管线"，代价是管线重建 |
| `set_shadow_settings` | `{"pointLightEnabled":bool}`、`.pointLightUseIndirect`、`.pointLightIndirectCullEnabled`、`.directionalEnabled` | 只需给要改的那个键 |
| `set_render_pipeline` | `{"target":"forward"\|"deferred"}` | 返回 `applied`；换管线后必须重新预热再截图 |
| `set_render_api` | `{"api":"vulkan"\|"opengl"}` | **记录下次启动使用的后端**，不做运行中切换。返回 `status: restart_required` 并回显 `running`（仍在跑的后端）/ `nextLaunch`（已记录给下次启动的）/ `reason`。写不进配置文件时返回错误，**不**说 `restart_required`。非法名是具名错误 |
| `get_render_api` | — | 返回 `running` / `nextLaunch` / `window` 三个独立事实。后端切换必须重启，`running` 与 `nextLaunch` 不同才是「已记录待重启」 |
| `set_debug_overlay` | `{"mode":"none"\|"normal_color"\|"normal_dir"\|"depth"\|"uv"}`；省略 `mode` 读当前值 | 前向管线的调试叠加层。**只有 forward 有**：deferred 上调用返回 `0` 并保持 `0`，不要把它当成失败。改完要等一帧再截图 |

`debug.*` 的键（来自 `RuntimeDebugPrimitivesSection.cpp` 的注册）。每个键写全名：缩写形式让
[agent-symbol-refs](../../../../Script/ya_tools/checks/check_agent_symbol_refs.py) 检查不到尾部的键，
改名时就会静默漂移。

- primitives：`debug.primitives.enabled`、`debug.primitives.drawShapes`、`debug.primitives.drawLines`、
  `debug.primitives.depthTest`
- normals：`debug.normals.enabled`、`debug.normals.onlySelected`、`debug.normals.maxMeshes`、
  `debug.normals.lengthScale`、`debug.normals.colorByDirection`、`debug.normals.skinned`、
  `debug.normals.static`

## 夹具（regression scene）

**夹具是数据，不在代码里建场景。** 场景文件在 `Example/HelloMaterial/Content/Scenes/`，
用 `--scene <path>` 或运行时 `scene.load` 加载；不要再往 `AppAutomationControlService` 里加
`create_*_regression_scene` 方法（有 lint 拦）。

两类夹具：

- **数据自包含**（相机在场景里、单独 load 就能画）：`Sprite2DProbe_d6_persp_ortho2`、
  `Sprite2DProbe_d12_persp_ortho2`、`Sprite2DProbe_d6_ortho_ortho4`、`Sprite2DProbe_d12_ortho_ortho4`、
  `Sprite2DProbe_d6_ortho_ortho8`（一个变体一个文件，文件名编码距离/投影/正交半高）。
- **数据 + 脚本给视图**（相机/灯光按夹具规则移出视锥，**单独 load 会全黑，这是正确行为**）：
  `BillboardProbe`、`NormalsProbe`。视线由测试在运行时用 `set_editor_camera` 给；
  liveness 检查也必须包含这一步，否则「稳定的全黑图」会一直通过。

两条硬约束：

1. **夹具自己的相机与灯光要挪出视锥**（例如放到 `(0,400,0)`）。它们的 companion 图标也是几何，
   压在测物上正是夹具要消除的干扰；视线由 `set_editor_camera` 给。
2. 场景里只留被测物。能一句话说清差异区里每样东西为什么在那里，才算夹具合格
   （见 [visual-regression](visual-regression.md) 的场景选择一节）。

## 通用

| 方法 | 参数 | 说明 |
| --- | --- | --- |
| `ping` | 无 | 探活 |
| `list_commands` | 无 | 脚本命令名册（不是原生方法名册） |
| `invoke` | `{"name":"<脚本命令>","args":{...}}` | 清点脚本命令的原生入口 |
| `eval_js` | `{"source":"..."}` | 在引擎侧跑一段脚本 |
| `get_log_census` | `{"min_level":300,"cursor":0,"limit":40}`，都可省 | 本次运行的日志签名统计：`frame`、`total_lines`、`cursor`、`entries`（`count`/`level`/`source`/`sample`/`signature`）、`tick_spam`。`level` 是 `Debug 100 / Trace 200 / Info 300 / Warn 400 / Error 500`；`tick_spam` 列出在多数帧里都出现的签名，用来抓 tick 里刷日志 |
| `quit` | 无 | 退出（`./ya control stop` 会替你调） |

新增方法时同步这张表；判据是表里每一行都能在 `bindMethods` 里找到同名注册。

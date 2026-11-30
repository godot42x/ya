# 反射即接口：agent 能做什么由类型系统决定

Status: **提案**（2026-11-30；手写方法盘点已完成，接口形状未定）

[总览](README.md)

## 缺口

今天 agent 进入引擎有两扇门，规则不一致：

| 门 | 位置 | 形状 | 问题 |
| --- | --- | --- | --- |
| 命令注册表 | `ScriptApiRegistry`（Core），注册在 `ScriptApiCore.cpp` / `ScriptApiAsset.cpp` / `EditorModule.cpp` | 名字 + doc + `argSchema` + callable；JS、`invoke`、`list_commands` 共用 | 方向对；约 50 个命令，`component.get/set` 已走反射序列化 |
| 手写 RPC 方法 | `AppAutomationControlService` 构造里的 `_methods.add(...)` | 每个需求一个方法 | 27 个（含 `ping`），其中 `get_point_light_pos`、`get_directional_light_info`、`entity_set_mesh_visible`、`create_billboard_regression_scene` 等都是某次调试的残留；无 schema |

第二扇门正是「为 AI 打补丁」：需求一来就加一个方法，最终长成 Unreal / Godot 社区 MCP 的样子
（社区 Godot MCP 有自称 300+ 工具的，见下）。工具越多，agent 越难选，文档越读不完。

另一个缺口：`eval_js` 是通用后门。它有用，但它绕过了 schema、事务与权限，任何「接口没覆盖」都会退回这里。

## 业界做法

- **Bevy Remote Protocol（BRP，0.15 起）**：JSON-RPC 2.0，方法是通用的 `world.query` / `get` / `insert` /
  `remove` / `spawn` / `mutate_component`，参数与结果经 reflect 序列化。组件新增不需要改协议。
  社区 `bevy_brp_mcp` 进一步把每个 BRP 方法连同 JSON schema 暴露给 agent；BRP 有 OpenRPC 自描述的提议
  （bevy issue #16744）。这是最接近「反射即接口」的现成样板。
- **Unity CLI（2026）**：`unity command` 走命令，`unity eval` 是后门；MCP 降为兼容层。说明一流厂商也在
  从「工具列表」退回「少量通用动词 + 求值」。
- **反例：Godot 社区 MCP**：有的服务器自称 300+ 工具、40+ 模块（转述）。工具数不是能力，是选择负担。

## 提议方向

1. **动词收敛为少数几个，名词交给反射**：`query`（按组件/类型/空间筛选）、`get` / `patch`（反射路径 +
   JSON 值）、`invoke`（反射方法或注册命令）、`describe`（类型的 schema）。手写方法逐个判定：
   能表达为这几个动词的删掉；表达不了的，先问是反射缺口还是真特殊。
2. **schema 从反射派生，而不是手写 `argSchema`**：`YA_REFLECT_*` 已有 189 处类型声明、字段元数据
   （`.assetReference()` 等）；字段的类型、范围、枚举文本应直接成为 JSON schema。注册命令的参数也用一个
   反射结构描述，不再写散 JSON。
3. **`eval_js` 保留但降级**：结果标注「绕过 schema」，并纳入事务（见 [世界即事务日志](world-as-transaction-log.md)），
   让后门的改动也可撤销、可审计。
4. **一个精简的 agent 入口文档由 schema 生成**：参照 vork 约 2,500 token 的入门，
   `describe` 的输出就是文档，不维护第二份手写说明。

## 判据

- 手写 `_methods.add` 的数目单调下降；每删一个，有对应的通用动词调用替代并有用例。
- 新增一个反射组件，agent 不改任何自动化代码就能 query / get / patch 它（一条用例证明）。
- `describe` 产出的 schema 与反射一致：改字段名后 schema 变、旧调用得到具名错误，而不是静默无效。

## 第一步：手写方法盘点（2026-11-30，已完成）

盘点对象是 `AppAutomationControlService::bindMethods` 的 27 个表项：26 个归入下面五类，另一个 `invoke` 是 registry 的入口。「调用方」只统计
`Script/`、`Engine/Test/`、`Example/` 与 skills 里的使用；「—」表示仓库内无调用。

### 可由 registry 现有命令替代（9）

| 方法 | 替代 | 调用方 |
| --- | --- | --- |
| `list_scene_entities` | `entity.list`（同样返回组件字段） | `AppAutomationControlJsTest` |
| `get_entity_info` | `entity.get`；它手拼的 transform / 三种灯 / layer 字段全是反射组件的子集 | `AppAutomationControlJsTest` |
| `entity_remove_component` | `component.remove`（同一个 `ECSRegistry::removeComponent`） | — |
| `list_billboard_components` | `entity.list` 按组件筛选（缺 `query`，见下） | billboard 集成脚本 |
| `list_overlay_sprites` | 同上；附加的世界中心是 transform 派生值 | — |
| `get_point_light_pos` | `query(PointLightComponent)` + 世界位置 | billboard 集成脚本 |
| `get_directional_light_info` | `query(DirectionalLightComponent)` | — |
| `find_entities_near` | `query` + 空间条件 | — |
| `set_app_state` | `runtime.play` / `runtime.stop` 已在 registry（编辑器注册）；缺 `simulation` | widgettree 编辑器 smoke |

后五个的共同缺口只有一个：**registry 没有按组件类型筛选的 `entity.query`**。补上它（可选带世界位置半径），
五个全部可删。涉及的组件（Billboard、三种灯、MeshRenderer、Render、Transform）都已有 `YA_REFLECT_BEGIN`。

### 需补反射或一个通用命令（5）

| 方法 | 缺什么 | 调用方 |
| --- | --- | --- |
| `set_shadow_settings` | `ShadowSettings` 没有反射（只反射了枚举），只能手拆四个 bool；补反射后是「渲染设置对象」的 get/patch | — |
| `set_render_setting` | 写 `runtime` 配置文档并重载管线；应成为 registry 里带 schema 的 `config.set` | visual-verification skill |
| `set_editor_config_value` | 同上，只是文档不同（`editor`）；与上一个合并为 `config.set{doc, key, value}` | billboard 集成脚本 |
| `set_render_pipeline` | 一个枚举属性；渲染运行时设置反射后即 patch | `editor_ui_probe.py`、launch-modes 参考 |
| `entity_set_mesh_visible` | 名字不实：它不是「隐藏」，而是清空 / 重新指派内置立方体。等价于 `component.set(MeshRenderer, {mesh})`，前提是内置网格有可写的资产引用 | sprite2d 集成脚本 |

### 宿主动作，保留为具名动词（7）

`ping`、`quit`、`capture_screenshot`、`capture_render_target`、`get_world_view_state`、`eval_js`、`list_commands`。
它们操作的是进程、帧与呈现，不是世界里的对象。`invoke` 是 registry 的入口本身。
其中 `get_world_view_state` 混了两类事实（运行状态 + 显示的 View），将来帧报告（见 [语义观测](semantic-observation.md)）
落地时并入。

### 属于编辑器，迁到编辑器注册的命令（3）

`set_editor_camera`、`select_entity`、`set_editor_gizmos_visible`。今天它们经 `IEditorAutomationControl` 接口反调编辑器；
编辑器已经在 `EditorModule` 里向 registry 注册 `runtime.play` / `editor.ui.*`，这三个应走同一条路，
`IEditorAutomationControl` 随之变窄。

### 测试夹具，改为场景文件（2）

`create_billboard_regression_scene`、`create_sprite2d_regression_scene`：用代码拼一个场景并激活。场景已是反射 JSON，
夹具应是测试目录里的 `.scene.json`，经 `scene.load` 加载；sprite2d 的四个参数（相机距离、投影等）在加载后
用 `component.set` 调。这样夹具脱离引擎二进制，改夹具不用重编。

### 盘点中发现的问题

1. **两扇门看到的不是同一个世界。** 手写方法用 `resolveControlScene`：编辑器在时优先取「创作场景」；
   registry 用 `getActiveScene()`。Play 期间 `EditorPlaySession` 持有创作场景与一份播放副本，于是
   `get_entity_info` 读创作场景、`entity.get` 读播放副本——同一个 id 可能得到不同结果（未实测，按源码推断）。
   收敛时必须先定下「命令默认作用于哪个场景」，并让调用方能显式指定；否则替换会悄悄改变测试语义。
2. **MCP 桥只暴露 registry。** `ya_tools.control.mcp` 的工具目录来自 `list_commands`，引擎不公布手写方法的列表，
   所以这些方法对 MCP 客户端不可见。每迁一个到 registry，MCP 就自动多一个带 schema 的工具——这是收敛的
   直接收益。
3. **id 口径不一。** 手写方法返回 `entt` 句柄（`uint32`），`select_entity` 却按 `uuid`（`uint64`）或名字查；
   registry 用 `entt` 句柄。句柄跨场景重载不稳定，agent 应拿到稳定的 UUID。属于 `query` 设计时要定的事。
4. **仓库内已无调用的方法**：`set_shadow_settings`、`list_overlay_sprites`、`find_entities_near`、`entity_remove_component`、
   `get_directional_light_info`、`select_entity`、`set_editor_gizmos_visible` 在仓库内没有任何调用（7 个），可以先确认
   是否有仓库外使用者。

### 推荐顺序

1. 定场景作用域（问题 1），写一条用例把现状钉住。
2. 加 `entity.query`（按组件类型，可选空间条件，返回 UUID 与句柄）。
3. 删掉 9 个「可替代」方法，同步改写 4 个调用脚本与 `AppAutomationControlJsTest`。
4. `config.set` 合并两个配置写入；`ShadowSettings` 与管线选择补反射后删掉对应方法。
5. 编辑器三个方法迁到 `EditorModule` 注册；两个夹具改成场景文件。

做完之后，手写方法只剩 7 个宿主动词。

## 风险

- 反射路径级 patch 会暴露内部字段：需要字段级的「可写」元数据，默认只读。
- 截图、渲染目标读回、帧推进这类宿主动作不是组件操作，应保留为少量具名动词，不硬塞进反射。

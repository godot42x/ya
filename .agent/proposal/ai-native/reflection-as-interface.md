# 反射即接口：agent 能做什么由类型系统决定

Status: **提案**（2026-11-30；缺口已核对源码，接口形状未定）

[总览](README.md)

## 缺口

今天 agent 进入引擎有两扇门，规则不一致：

| 门 | 位置 | 形状 | 问题 |
| --- | --- | --- | --- |
| 命令注册表 | `ScriptApiRegistry`（Core），注册在 `ScriptApiCore.cpp` / `ScriptApiAsset.cpp` / `EditorModule.cpp` | 名字 + doc + `argSchema` + callable；JS、`invoke`、`list_commands` 共用 | 方向对；约 50 个命令，`component.get/set` 已走反射序列化 |
| 手写 RPC 方法 | `AppAutomationControlService` 构造里的 `_methods.add(...)` | 每个需求一个方法 | 28 个，其中 `get_point_light_pos`、`get_directional_light_info`、`entity_set_mesh_visible`、`create_billboard_regression_scene` 等都是某次调试的残留；无 schema |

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

## 第一步

盘点 28 个手写方法：逐个标「可由 registry 现有命令替代 / 需补反射 / 真特殊（截图、退出等宿主动作）」。
结论写进本文件，不改代码。

## 风险

- 反射路径级 patch 会暴露内部字段：需要字段级的「可写」元数据，默认只读。
- 截图、渲染目标读回、帧推进这类宿主动作不是组件操作，应保留为少量具名动词，不硬塞进反射。

# 世界即事务日志：编辑、撤销、热重载、并发同源

Status: **提案**（2026-11-30；形状未定）

[总览](README.md)

## 缺口

今天「改世界」有多条路径，各自处理撤销与通知：

- 编辑器的撤销按领域分（`EditorComponentUndo`、`EditorTilemapUndo` 等），见 `plan/editor-undo-redo/`；
- registry 的 `component.set`、`entity.create` 直接改 ECS，不进撤销栈；
- `eval_js` 任意修改，无记录；
- 资源热重载（shader、Lua）各有一套通知。

于是 agent 的改动**不可撤销、不可审计、不可合并**；两个 agent 同时改一个场景没有冲突概念。

## 业界做法

- **Our Machinery 的 The Truth（2018）**：所有编辑数据在一个带历史的对象模型里；撤销 = 回退历史，
  复制粘贴 = 克隆对象，依赖追踪、协作都从同一数据模型派生，不用命令模式逐个手写。
  （[设计文章](https://ourmachinery.com/post/the-story-behind-the-truth-designing-a-data-model)）
- **OpenUSD + Omniverse**：非破坏性的层（sublayer / reference / variant）组合场景；Nucleus 在层上做实时多用户
  同步。「改动是一层 delta，可开可关」是很适合 agent 的语义。
- **CRDT（Automerge / Loro）**：JSON 文档级的无冲突合并，已有浏览器内实时协作 3D 编辑器的实践（转述）。

## 提议方向

1. **一个变更入口**：所有对场景权威状态的修改都表达为反射路径上的操作（create / destroy / patch），
   进入同一个日志。编辑器 UI、registry 命令、脚本后门都走它。撤销、脏标记、保存、热重载通知从日志派生。
2. **事务**：一组操作原子提交，带来源（哪个 agent / 用户 / 工具）与说明。agent 的一次任务 = 一个事务，
   可整体回退。
3. **世界分支（delta 层）**：agent 在一层 delta 上工作，主场景不动；产出物是「一份场景 PR」——
   结构 diff + 前后截图 + 帧报告 diff（见 [语义观测](semantic-observation.md)）。人 review 后合并。
   多个 agent 各开一层，冲突在层合并时按路径检测。
4. **与资产格式的关系**：资产仍是反射 JSON 文本（见 [资产定义](../asset-definition.md) 的边界），日志是
   编辑期的派生，不成为第二种落盘格式。

## 判据

- 经 registry 的一次 `component.set` 能被编辑器撤销（今天不能）。
- 一个 agent 事务回退后，场景序列化与事务前逐字节相同。
- 两个 delta 层改同一路径时，合并给出具名冲突（路径 + 两个来源），而不是后写覆盖。

## 第一步

与 `editor-undo-redo` 计划对齐：列出今天所有修改场景的入口，标注哪些进撤销栈、哪些不进。

## 风险

- 高频运行时修改（物理、动画）不应进日志：日志只覆盖**编辑期权威数据**，运行时状态是派生。
  分界要写成规则，否则日志会被 tick 写满。
- CRDT 不是必需品：单机多 agent 用路径级锁 + 层合并可能就够，先别引入库。

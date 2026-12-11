# R1 fuzz 批判：EditorComponentUndo（oldmain 实现）

## 结论

**不 cherry-pick，按当前 `main` 的 `EditorComponentOps` 重写。** oldmain 的设计成立：
结构变更本来就是一对闭包，不需要扩展 `FUndoCommand`；但旧提交夹带了后来的
`FUndoStackSource`、`EditorTheme.h` 路径、Inspector 家族样式等与当前树不同的接口。
直接合并会把一条 undo 改动变成多线冲突。

建议拆成 3 个提交（仍在 1–10 commit 批次内）：

1. 新增 `EditorComponentUndo.h/.cpp`，接口与当前 `EditorComponentOps` 对齐；
2. `EditorInspectorTab` 的 Remove / Add Component 改调 undoable 入口，加结构变更 hook；
3. 新增 `EditorComponentUndoTests.cpp`，含逐字段、部分失败、缺失 UUID、销毁实体和一次 fuzz 往返。

## oldmain 实现的可复用部分

| 部分 | 判断 |
| --- | --- |
| 快照用 `stableEntityUUID`，不用 `Entity*` | 正确；重放时现查 |
| 完整反射快照 + 创建 funnel + `onPostSerialize` + `notifyComponentEdited` | 正确；当前 main 这些符号都在 |
| 多选一条命令 | 正确；一次用户动作一条 undo |
| 命令只存 label + 闭包 | 正确；不需要新命令类型 |
| 测试覆盖 6 条场景 | 方向对，但覆盖不到“部分成功”和“栈生命周期” |

## fuzz/对抗审查发现

### F1（高）：部分添加成功时，undo/redo 的实体集合不准确

`addAuthoringComponentUndoable` 先算 `affected`（每个实体逐个 `canAdd`），再调用
`addAuthoringComponent(affected, type)`；后者只返回 bool，不告诉调用方**哪些实体真的加上了**。
若某个实体在检查后、创建前状态变化（或 `addComponentByName` 返回空），旧代码仍会为它
捕获 `after`（配置为空），并把 UUID 放进命令：

- redo 的 restore 会尝试给它创建空组件，制造用户没添加过的组件；
- 命令 label 的“Add X”与真实结果不一致。

同类问题在 remove：某些实体移除失败时，快照仍进命令；undo 恢复时 `canAdd` 因组件还在而跳过，
表面不崩，但命令数量与状态已经不一致。

**修法**：让 ops 层返回真实受影响集合，或在每个实体操作后重新检查 `hasComponent` 生成快照；
不要拿“计划集合”当“实际集合”。这是重写时必须补的语义，不是测试补丁。

### F2（中）：命令闭包捕获裸 `Scene*`

`FUndoCommand` 的注释明确说栈本身不存 ECS/Scene 指针；旧实现把 `Scene* &scene` 捕获进闭包。
文档级 undo 栈通常与 scene 同寿命时成立，但一旦文档切换/重载而栈未清空，重放就是悬空。
当前 `EditorTransformUndo` 也这么做，所以不是本批新增的架构债；但 R1 必须核对
`UndoStack::clear()` 的调用边界，并考虑改存 `EditorLayer*` 或 scene identity 再解析。
至少要在 review 里写清“谁保证 scene 比 stack 长”，不能默认。

### F3（中）：测试的 `CameraComponent` 字段与本树版本需要核对

oldmain 测试手写 `_projection/_orthoHalfHeight/_pixelsPerUnit/_referenceHeightPx...`，
当前 `CameraComponent` 若字段改名或增删，测试会编译失败。必须用当前反射字段重新写
`authorCamera/expectAuthoredCamera`，并让“写满非默认值”覆盖当前全部字段，不能只搬旧列表。

### F4（低）：`notifyChanged` 的触发次数可能多于一次

`restoreComponents`/removeComponents 内部先 `notifyChanged`，外层 undoable 又调用一次；
oldmain 的测试只断言 `changed > 0`，没有断言精确次数。回调接的是 `markSceneDirty +
notifyHierarchyChanged`，多次重建会让 Inspector 重复 refresh。重写时明确“每条命令一次”，
测试用精确计数。

### F5（低）：当前 Inspector 的按钮结构不是 oldmain 的 `labeledButton`

当前 main 的 Remove 是 `labeledButton` + `header_button`，oldmain 提交已改成自定义 label +
`bindLabel`。本批只改 callback，不搬旧 UI 改动；否则会把样式/本地化线一起拖进来。

## 建议的验收

- 单元：逐字段还原（当前 `CameraComponent` 全字段）、多选一条命令、添加撤销/重做、
  SceneBus added/removed 计数、部分实体已有/没有组件、实体销毁后 undo 不复活。
- fuzz 往返：固定 seed 随机生成 `CameraComponent` 字段值（含浮点边界），循环
  add→undo→redo→remove→undo，每轮断言字段逐位/近似相等且 `getOwner()==entity`。
- 真实启动：`./ya run-editor HelloMaterial -- --exit-after-frame=1` 退出 0；
  完整测试 `./ya test --target ya`。

## 合并判据

R1 只有同时满足以下条件才合：
1. F1 的“实际受影响集合”语义修正；
2. F2 的 scene 生命周期有明确保证或改存可解析 identity；
3. 测试覆盖当前字段，并通过随机往返；
4. 不改动 oldmain 的编辑器主题/本地化/Inspector 家族外观。

## R1 实现状态（2026-11-18）

已按本审查重写，代码在 `[game-editor] 组件增删进 undo`（未合入 main）。F1（部分成功过滤）与 F4（回调次数）已修；
F2 的 scene 生命周期由 `EditorDocumentSession` 持有 undo stack 的边界负责，待 review 确认；
`EditorComponentUndoTest` 7/7，邻域 23/23，编辑器 1 帧 exit 0。

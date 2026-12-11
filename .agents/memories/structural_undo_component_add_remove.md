---
title: 组件增删进 undo：结构变更与字段值编辑不是一类事
triggers: 组件增删进 undo——结构变更 = 反射快照 + 重放（走创建/移除 funnel，别用「删了再重加」），多选一条命令，命令只存实体 UUID，UI 靠 `notifyHierarchyChanged` 重建 section；含「`undo()` 返回值不是「场景变了」」等测试判据
domain: scene-asset
---

# 组件增删进 undo：结构变更与字段值编辑不是一类事

## 背景

用户裁决「移除组件不弹确认、靠 undo 反悔」，而这前提原本不成立：`addAuthoringComponent` /
`removeAuthoringComponent` 只改实体，**没有任何 pushUndo**；同一份 Inspector 里「属性字段编辑」
却是有 undo 的。于是点 Remove = 不可逆地丢掉组件全部配置，只有一个 hover 变红的视觉提示。

## 做法（`GameEditor/UI/Ops/EditorComponentUndo.*` + Inspector 接线）

- 结构变更的 undo 命令 = **快照 + 重放**，不是「删了再重加」：移除前用
  `ReflectionSerializer::serializeByRuntimeReflection` 把组件序列化下来，undo 时走
  `Entity::addComponentByName` 重建再 `deserializeByRuntimeReflection` 回填。
  序列化取**完整 JSON**，不要用场景文件那种「省掉等于默认值的字段」的裁剪版——回填要精确。
- 重建必须走**创建 funnel**（`addComponentByName` → `detail_component_mutation::addComponent`），
  它负责 `setOwner` + `SceneBus::onComponentAdded`；直接 `registry.emplace` 会悄悄丢掉这两件事。
  移除同理走 `removeComponentByName`（`prepareForRemove()` + `onComponentRemoved`）。
  回填字段后补 `onPostSerialize()`（场景加载器写完字段做的同一件事）+ `scene.notifyComponentEdited`。
- 命令里只存**实体 UUID**，重放时 `scene->getEntityByUUID` 现查：命令可能活过实体，也可能活在
  场景重载之后。查不到就跳过，不是错误。
- **多选 = 一条命令**（一次用户动作），否则用户要按多次撤销。
- 添加的反向：undo 移除本次创建的组件，redo 用「创建后立刻快照」的状态重建——组件创建时可能
  初始化字段/派生物，redo 不能假设「拍脑袋的默认值」。
- UI 侧：命令闭包捕获 **EditorLayer***（不是 tab），回调实体是 `markSceneDirty + notifyHierarchyChanged`。
  这一步不是装饰：`notifyHierarchyChanged` 触发 Inspector `refresh()` 重建 section，否则撤销回来
  的组件没有对应 section，旧 section 还拿着已释放的组件指针。

## 判据（会再犯）

- `UndoStack::undo()` 的返回值是「栈里确实有一条命令被执行」，**不是**「场景变了」。
  写测试时别断言 `EXPECT_FALSE(undo.undo())` 来表达「没有效果」（我第一版就这么写错了）。
- 结构变更的 undo 用例必须用**带非默认值**的组件：空组件/默认值蒙得过「重建了一个新的」这种实现。
- 悬挂引用的正确检查点：`SceneBus::onComponentAdded/onComponentRemoved` 是否发出、`getOwner()` 是否
  指回实体、实体被销毁后重放是否变成 no-op（`getEntityByUUID` 返回 nullptr，而不是悬垂指针）。

## 位置

- `Engine/Source/Applications/GameEditor/include/GameEditor/UI/Ops/EditorComponentUndo.h`
- `Engine/Source/Applications/GameEditor/UI/Ops/EditorComponentUndo.cpp`
- 接线：`EditorInspectorTab` 的 Remove 按钮与 Add Component 菜单；hook 在 `makeComponentStructureHook()`
- 用例：`Engine/Test/Source/Integration/EditorComponentUndoTests.cpp`（6 例）

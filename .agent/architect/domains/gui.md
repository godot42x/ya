# GUI（GUI）

范围：`Engine/Source/Framework/GUI` 与编辑器/宿主侧基于 WidgetTree 的界面组装。对应 target：`ya-gui-widgets`、`ya-gui-compose`、`ya-gui-host`、`ya-gui-tooling`、`ya-gui-framework`。

## 条款

### GUI-PROTO-01 界面子树统一经声明式构建器离线组装后再一次性挂载

- 状态：提议
- 规则：
  - 组装界面子树时必须使用声明式构造 DSL（`GUI/Declarative/Build.h` 与 `CompoundBuilder.h`：`.child()` / `.children()` / `ui::when` / `ui::ifElse` / `ui::compound<T>`，编辑器按钮统一经 `EditorListRows.h` 的 `labeledButton` / `iconLabeledButton` 嵌套 `UIText` 子标签）在离线状态下完整构造整棵子树，最后在边界调用一次 `addDetachedChild(...)` 或 `ui::attach(tree, rootHost, root.release(), slot)` 接入 `WidgetTree`。
  - 禁止把声明式 builder 降格为 `std::make_shared` 工厂：即禁止每建一个节点就立即 `.share()` + 逐步调 `ui::attach(tree, *parent, child)` 边挂树边拼装、直接戳控件底层私有/半私有成员（`combo->_items = ...`、`combo->_onSelectionChanged = ...` 而绕过 `.setItems()` / `.setSelectedIndex()` / `.setOnSelectionChanged()`），或误把 `ui::button(key, displayName)` 的调试名参数当作按钮可见文字（`UIButton` 是无文本属性的 `ContentControl`）。
- 理由：边挂树边拼装要求处处透传 `WidgetTree&`，破坏 `Build.h` 的离线声明式组合、编译期槽位类型校验与 `ConstructStateContractTest` 保护的构建期状态归一，且漏建按钮子标签会导致界面出现空白无字按钮（反例：`3de5ab873` 中的 `EditorMeshRendererSection.cpp`、`EditorMaterialParamsEditor.cpp`、`EditorDocumentEditorTab.cpp`）。
- 验证：test:DeclarativeContractTest*；test:ConstructStateContractTest*；review
- 偏差：
  - `GameEditor/UI/Sections/EditorMeshRendererSection.cpp`、`EditorMaterialParamsEditor.cpp`、`GameEditor/UI/Tabs/EditorDocumentEditorTab.cpp`（引入于 `3de5ab873`，计划在 P8 编辑器闭环中一并重构清零）。

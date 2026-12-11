# P4–P8 实施细则与防跑偏蓝图

本文件为 `asset-material-pipeline` 剩余阶段提供**精确到 target、复用入口、禁止项与分段对账点**的落地指南，消除计划只写黑盒目标导致 subagent 闭门造轮子的空间。跨模块长期不变量见架构契约提议：[RES](../../architect/domains/resource.md)、[WORLD](../../architect/domains/world.md)、[RENDER](../../architect/domains/render.md)。

---

## 全局派发铁律（每阶段必守）

1. **两段式检查点**：凡引入新公开头文件/序列化结构或批量改写内容文件，**第一段只做头文件 + 核心单测 + 样例 JSON 对账（严禁 `git commit`）**，经主程序核准后再进第二段写 UI/全量迁移与提交。
2. **强制复用清单**：写任何新文件前先对照下表复用既有基础设施，遇阻立即 `send_message(agent: "lead")`，严禁自造平行小轮子。

---

## P4 收口核对表（双子结构材质槽 + 可读网格 Hint + Godot 式面板）

- **Target 归属**：
  - `ya-resource-core`：`BuiltinMeshAssets`、`MaterialDocument`（`FInPlaceMaterial` 强类型反射实例容器、`FMaterialSlot{asset, inPlace}`、`FMaterialFamilyRegistry`、`registerDocument<FMaterialDocument, MaterialDocumentTraits, MaterialAssetRef>`）。
  - `ya-resource-runtime`：`"builtin"` format 解码器（接 `PrimitiveMeshCache` 返回 `AssetSlot<Mesh>`），`MeshAssetRef : AssetRef<Mesh>`。
  - `ya-render-3d`：`FPBRMaterialParams` / `FPhongMaterialParams` / `FUnlitMaterialParams`（`YA_REFLECT`）、`FMaterialFamilyEncoderRegistry`、`MaterialRuntimeCache`（同 `asset.uuid` 共享同一 `Material*` 实例合批）、`MeshRendererComponent`。
  - `ya-game-editor`：`EditorMeshRendererSection`（注册进 `EditorComponentSectionRegistry`，支持组件内选 `asset`、展开 `inPlace` 绑 `PropertyGraph` / `EditorAutoPropertySection`、`Save as Material Asset`、`Make Unique`）+ `EditorDocumentEditorTab` 双击编辑 `.ya.material.json`。
- **硬禁令**：禁止 `MeshAssetRef` 存 `mutable Mesh*`；禁止 `FInPlaceMaterial` 存 `nlohmann::json`；禁止改坏 `Suzanne` / `Backpack` / `Terrain` 等 P7 实体；禁止无 `hint` 的裸 UUID。

---

## P5 预制体与实例（`.prefab.json` + Override）实施蓝图

- **Target 归属**：
  - `ya-scene-core` / `ya-scene-serialization`：`FPrefabDocument`（注册 `PrefabRef : AssetRef<FPrefabDocument>` 经 `AssetTypeRegistry::registerDocument` 接入，`type = "prefab"`, `version = 1`）、`PrefabInstanceComponent`（场景实例根持久态）、`PrefabNodeComponent`（仅运行期标记 `{instanceRoot, nodeId}`，**不注册进场景持久组件序列化**）。
  - `ya-game-editor`：拖拽 `Prefab` 入场景生成实例；`PropertyGraph` / Inspector 修改带 `PrefabNodeComponent` 的实体字段时写入实例根 `overrides[nodeId][compName].insert(fieldName)`，绘制加粗覆盖标记与 `Revert` 按钮；层级右键 `Save Subtree as Prefab...`。
- **必须复用的既有设施**：
  - 组件读写直接调 `SceneSerializer` / `ReflectionSerializer` 现有的单组件反射读写函数（与 `.scene.json` 100% 同一入口，确保 `MeshRendererComponent` 的 `FMaterialSlot`、`TransformComponent` 等零特判往返）。
  - 引用边扫描直接复用 `AssetReferenceWalk`（预制体 `nodes[].components` 与场景 `overrides` / `addedComponents` 走同一套组件反射 walk，再加 `prefab` 引用边）。
- **硬禁令（防跑偏）**：
  - **严禁靠运行期内存值与预制体默认值做 JSON diff 来推断哪些字段被覆盖**！覆盖存在性必须存储在显式集合（如 `overrides` 表）中；游戏运行期 Lua 脚本改位置/材质绝不能污染覆盖表。
  - **严禁把展开后的 `PrefabNodeComponent` 子实体存进 `.scene.json`**！场景保存时跳过展开生成的内部节点，只保存实例根声明与挂载的外部 `children`（带 `parentNode`）。
  - 未匹配到当前预制体节点/组件/字段的残留覆盖必须原样保留在 `PrefabInstanceComponent` 内存结构中并原样写回，绝不静默吞掉。
- **第一段检查点**：先交 `FPrefabDocument` / `PrefabInstanceComponent` 头文件 + 展开/覆盖/重展开/未解析保留/禁嵌套的纯 C++ 单测（`PrefabInstanceTest`），不写编辑器 UI、不 commit，对账通过再做第二段。

---

## P6 glTF 导入与蒙皮动画闭环实施蓝图

- **Target 归属**：
  - `ya-resource-loader`：`GltfAssetImporter : IAssetImporter`（注册 `type = "gltf"`，后缀 `.gltf` / `.glb`，`FGlTFImportSettings` 用 `YA_REFLECT` 定义，含 `materialFamily`），复用 `TinyGLTF` 输出契约 §4.6 四类产物：规范化无材质 `glb-v1`、内嵌纹理 `image-v1`、材质子资产 `material-v1`（直接调 `MaterialDocument` 序列化器写出扁平 JSON！）、节点层级 `prefab-v1`（直接调 P5 `FPrefabDocument` 序列化器写出！）。
  - `ya-resource-core`：`AssetOperations` 增加 `relink` 与 `extract`（提取材质子资产为独立 `.ya.material.json` 并在源侧车写 `remap`），CLI `ya-asset relink|extract` 薄转发。
  - `ya-resource-runtime`：注册 `"glb-v1"` 的 `Mesh` / `Skin` / `Animation` format 解码器（按 `FAssetDecodeRequest::product->entry` 解码，打包态按 `AssetRecord::packagedEntry` 解码）。
  - `ya-render-3d` + `Engine/Shader/Slang/`：扩展 `FPBRMaterialParams` 与 Slang `PBRParamsData`（以 Slang 生成头为唯一 GPU 布局权威），新增 `SkinnedMeshRendererComponent`（`MeshAssetRef mesh`, `SkinAssetRef skin`, `std::vector<FMaterialSlot> materials`）与 `AnimatorComponent`（按名字索引动画子资产 `AnimationAssetRef`）。
- **硬禁令（防跑偏）**：
  - `material-v1` 与 `prefab-v1` 严禁手拼 JSON 字符串！必须构造 `FMaterialDocument` / `FPrefabDocument` 调各自唯一序列化函数生成，保证与原生文档 100% 同构。
  - 子资产 `hint` 必须遵循 `<Mount>://<rel>#Mesh/<Name>`、`#Material/<Name>`、`#Animation/<Name>`、`#Prefab`。
  - Slang 改动必须先跑构建更新生成头，严禁手写 C++ UBO 镜像结构。
- **第一段检查点**：先对齐 `FPBRMaterialParams` + Slang diff + `GltfAssetImporter` 产物清单与子资产标签单测（`AssetClosure` 夹具），确认无平行序列化后再接渲染与打包冒烟。

---

## P7 离线 Assimp 拆分、模型全量迁移与旧链清零蓝图

- **Target 归属**：
  - 新建 `Engine/Source/Framework/Resource/Import/xmake.lua`（target `ya-resource-import`）：承载 `Assimp` -> 规范化 `glb-v1` + `material-v1` + `prefab-v1` 导入器。**仅 `ya-asset` 与 `ya-game-editor` 依赖 `ya-resource-import`**；从 `ya-resource-loader` 移除 `assimp` 依赖，验证 `ya-runtime` 链接命令零 `assimp`。
  - 第三方只读模型（`Engine://ThirdParty/...`）一律经 P1.8 的 `<projectRoot>/.ya-meta/Engine/ThirdParty/...` 生成外部侧车，不拷贝源模型进 `Content/`。
  - 迁移 `HelloMaterial`（`Suzanne`、`Backpack` 等）与其它场景里的全部 `ModelComponent` 为 P5 预制体实例；同步为 `TerrainComponent` 接入统一 `FMaterialSlot`，然后**一次性彻底删除** `ModelComponent`、`ModelInstantiationSystem`、`ManagedChildComponent`、`MeshSource`、`StaticMeshComponent`、`SkinnedMeshComponent`、`Phong/PBR/UnlitMaterialComponent`、`MaterialComponent<T>`、`SkeletonAnimatorComponent` 与 `AssetDomain<Model>`。
- **第一段检查点**：先完成 `ya-resource-import` target 隔离（确认 `ya-runtime` 不链 `assimp`）与单个复杂模型（`Backpack` + 1 个骨骼动画模型）导入对照，再批量迁移剩余场景并删旧类。

---

## P8 编辑器闭环实施蓝图

- **全部文件/资产写操作零复制**：内容浏览器的移动、改名、删除、`relink`、`extract` 必须直接调 `Resource/Core/Tooling/AssetOperations`（与 `ya-asset` CLI 同一套 C++ 实现），UI 层只负责弹窗确认、刷新内存 `AssetRegistry` 与打开文档会话。
- **源资产侧车编辑**：选中源资产（纹理、glTF、OBJ/FBX）时，Inspector 直接反射绑在导入器 `settingsType()`（如 `FTextureImportSettings`、`FGlTFImportSettings`）实例上，点 `Apply` 写侧车（自有写源旁、外部写 `Project://.ya-meta/`）并调 `AssetImportService` 同步重导入刷新槽位代数。
- **强制遵守 `GUI-PROTO-01` Constructor DSL 并清零 `3de5ab873` 与 `a0a0da63b` 造轮子技术债**：
  1. **UI 层**：P8 新增全部 UI 以及存量 `EditorMeshRendererSection.cpp`、`EditorMaterialParamsEditor.cpp`、`EditorDocumentEditorTab.cpp`、`EditorInspectorTab.cpp`（预制体覆盖区必须删掉硬编码最多显示 4 行的 `for (int index = 0; index < 4; ++index)` 假列表，改为动态容器 / `UIKeyedChildReconciler` + `labeledButton` 并接入 `UndoStack`）统一使用嵌套声明式构造 DSL（`.child()` / `.children()` / `ui::when` / `ui::compound<T>` + typed builder setters），并在 P8 验收截图核查按钮文字真实可见。
  2. **文档头、依赖扫描与存储复用（清零 `a0a0da63b` 重复轮子）**：`PrefabDocument.cpp` 与 `MaterialDocument.cpp` 删掉手写的 `readHeader`，统一复用 `parseAssetDocumentHeader`；`PrefabDocument.cpp` 删掉复制弱化版的组件引用扫描循环（修复漏扫预制体内 `LuaScriptComponent` 的缺陷），与 `AssetDependencyProducers.cpp` 共用单一 `collectComponentMap` 入口；`EditorPrefabOps.cpp` 删掉手写 `loadPrefabDocument` 与裸拼 `mount->root` 写盘（遵守 VFS 单门禁并同步更新 `IDocumentAssetStore<FPrefabDocument>` 与 `AssetRegistry`）；收敛 `PrefabDocument` / `PrefabInstance` 手写 JSON 样板，复用反射序列化与 `SceneSerializer` 实体子树读写。

# 世界域（WORLD）

范围：ECS 核心与系统、节点层级、场景与预制体文档、实例化与覆盖（Override）、序列化与组件联动。
对应 target：`ya-ecs-core`、`ya-ecs-systems`、`ya-component-linkage`、`ya-hierarchy`、`ya-scene-core`、`ya-scene-runtime`、`ya-scene-serialization`、`ya-scene-2d`、`ya-scene-3d`。
遵循规则与权限见 [README](../README.md)；依赖上界见 [system.md](../system.md) `SYS-DEP-05`。

---

## 条款

### WORLD-AUTH-01 预制体与场景共用同一组件反射序列化，禁止平行节点格式

- 状态：提议
- 规则：
  - 用户自建 `.prefab.json` 与模型导入产出的 `prefab-v1` 必须使用完全相同的文档结构、加载器与展开代码；节点内 `components` 的读写必须直接复用 `SceneSerializer` / `ReflectionSerializer` 的单组件反射序列化入口，禁止为预制体另写第二套组件 JSON 编解码器。
  - v1 预制体文档内部禁止包含嵌套预制体实例，加载时直接拒绝报错。
- 理由：两套序列化必然导致新增组件或字段（如 `FMaterialSlot`、`AnimatorComponent`）在场景能存、在预制体里丢失。
- 验证：test:Prefab*（P5 接入）；test:SceneSerializerTest*；review
- 偏差：
  - `.prefab.json` 加载与展开尚未实现（P5 目标）；当前模型层级仍由 `ModelInstantiationSystem` 运行期生成 `ManagedChildComponent`（P7 删除）。

### WORLD-AUTH-02 预制体实例覆盖以显式集合记录存在性，运行期展开态不落盘

- 状态：提议
- 规则：
  - 场景中的预制体实例只持久化源预制体 `AssetRef`、显式 `overrides`（粒度固定为 `(nodeId, componentName, topLevelPropertyName)`，数组整体替换）、`addedComponents`、`removedNodes` 与挂载的额外 `children`。
  - 覆盖是否存在由独立的显式记录决定，严禁在保存时通过“当前内存值与预制体默认值做 diff”反推覆盖（运行期脚本修改组件不记入覆盖、不污染存档；编辑器 Inspector 修改才登记覆盖，Revert 移除登记）。
  - 展开生成的实体携带不序列化的运行期标记 `PrefabNodeComponent{instanceRoot, nodeId}`；场景保存时只写实例声明，严禁把展开后的子实体重复存盘。对不上预制体当前结构的未解析覆盖必须原样保留在实例数据中并向编辑器报告，严禁静默丢弃。
- 理由：用运行期值 diff 猜覆盖会把游戏运行时的临时状态误存进场景，也会抹掉用户刻意锁定的“与默认值相同”的覆盖；静默丢弃未解析覆盖会在模型重导入改名后造成不可逆的数据丢失。
- 验证：test:Prefab*（P5 接入）；review
- 偏差：
  - 尚未实现（P5 目标）。

### WORLD-EXT-01 跨模块复合值类型的引用扫描通过 FAssetReferenceFacet 接入

- 状态：提议
- 规则：
  - 凡拥有自定义 `FJsonFacet` 且内部嵌套了 `AssetRef` 的复合值类型（如 `FMaterialSlot`），必须同时在反射 `TypeRegistry` 上登记 `FAssetReferenceFacet`，将内部资产引用委托回 `AssetReferenceWalk`；`Scene` 与 `.prefab.json` 的依赖扫描器只遍历反射属性与该 facet，禁止在扫描器内按具体业务组件名硬编码特判。
- 理由：保证新组件、新材质槽或插件自定义类型无需修改 `Core` 或 `Scene` 扫描器即可纳入打包闭包与 `asset check`。
- 验证：test:AssetDependencyScanTest*；test:MaterialDocumentTest*；review
- 偏差：
  - `LuaScriptComponent` 因脚本资产化延后（[D8](../../plan/asset-material-pipeline/decisions/D8-lua-script-assets-deferred.md)）暂留路径特判。

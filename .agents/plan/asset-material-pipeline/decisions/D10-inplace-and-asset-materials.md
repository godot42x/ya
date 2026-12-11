# D10 统一材质槽（同时持有资产引用与强类型原地材质）及可读网格 Hint

状态：accepted（2026-11-17 第二版，用户确认合并旧材质组件并采用双子结构）

## 背景与为什么合并三个旧材质组件

1. **为什么合并 `PBR` / `Phong` / `UnlitMaterialComponent`**：
   - 旧实现把着色模型绑死在 C++ 组件类型名上：切换着色模型必须删旧组件加新组件、误挂两个材质组件会被渲染提取器重复绘制两遍、单网格多子图元无法挂多个同类型材质组件、P5 预制体单字段覆盖无法跨组件替换材质，且全引擎 5 处硬编码组件类型名单。
   - 引入共享 `MaterialAssetRef` 后，多实体引用同一资产直接复用同一个运行时 `Material*`（相同 `materialIndex`），渲染排序合批天然生效。
   - 旧的 `PBR/Phong/UnlitMaterialComponent` 仅为 P7 前尚未迁移的 `ModelComponent` / `TerrainComponent` 暂留，P7 随 `ModelComponent` 一并彻底删除。
2. **两次反例教训**：
   - 反例一：按参数哈希把 `HelloMaterial` 的单次参数几何体批量生成 84 份 `<family>_<hash>.ya.material.json` 垃圾资产。
   - 反例二：把就地材质做成运行期持有无类型 `nlohmann::json values` 的黑盒，且未在组件 Inspector 上提供原地展开编辑与新建资产，同时 `MeshRendererComponent.mesh` 只写裸 `uuid` 丢失可读 `hint`。

## 决定

1. **强类型原地材质 `FInPlaceMaterial`（零运行期 JSON 黑盒）**：
   - C++ 内存结构直接持有 `std::string family`、可选 `MaterialAssetRef parent`，以及由 `FMaterialFamilyRegistry` 按 `family` 实例化的**真实 C++ `YA_REFLECT` 参数结构体实例**（如 `FPBRMaterialParams` / `FPhongMaterialParams` / `FUnlitMaterialParams`，含颜色、标量与 `TextureSlot`）。严禁在运行期用 `nlohmann::json` 充当参数存储。
   - `FMaterialFamilyRegistry`（位于 `Resource/Core`）保存 `{name, paramsType, create, clone, destroy, equals}`（由模板 `registerFamily<ParamsT>(name)` 自动生成，禁止注册与保留键 `type/version/uuid/family/parent` 重名的字段）；GPU `Material*` 编码器留在 `Render3D`。
   - 序列化时直接扁平写出 `family`、可选 `parent` 以及相对默认实例（或 `parent` 生效值）发生变化的顶层反射字段，不额外包一层 `"values"`：
     ```json
     {"family": "pbr", "albedo": [0.5, 0.0, 0.0], "metallic": 0.5, "roughness": 0.67}
     ```
   - 可复用材质文档（`.ya.material.json`）就是文档头 `{type: "material", version: 1, uuid}` + 同一份扁平 `FInPlaceMaterial` 字段。
2. **双子结构材质槽 `FMaterialSlot`**：
   - `FMaterialSlot` 同时持有两个明确子结构：
     - `MaterialAssetRef asset;`（共享材质资产引用，非空时优先驱动渲染并共享同一 `Material*` 合批）
     - `FInPlaceMaterial inPlace;`（`asset` 为空且 `inPlace.hasFamily()` 时驱动渲染）
   - 两者皆空时序列化为 `{}`（走默认 fallback 绘制桶）；仅设 `asset` 写 `{"asset": {"uuid": "…", "hint": "…"}}`；仅设 `inPlace` 写 `{"inPlace": {"family": "…", …}}`。
   - 通过 `FAssetReferenceFacet` 统一向 `AssetReferenceWalk` 报告 `asset`、`inPlace.parent` 及 `inPlace` 反射参数内 `TextureSlot` 的纹理 UUID。
3. **Godot 式组件内编辑与一键转资产**：
   - `GameEditor` 为 `MeshRendererComponent` 注册专属组件面板：每个材质槽直接展示 `asset` 选择器；当 `asset` 为空时原地展示 `family` 下拉框并将 `PropertyGraph` / `EditorAutoPropertySection` 直接绑在 `inPlace` 的强类型反射参数实例上实时调参；提供 **「另存为材质资产…」**（将当前 `inPlace` 落盘为 `.ya.material.json` 并绑定 `asset`）与 **「拷为原地材质 (Make Unique)」**（将 `asset` 生效参数拷入 `inPlace` 并清空 `asset`）。
4. **`MeshAssetRef` 标准槽化与强制可读 `hint`**：
   - `MeshAssetRef` 必须继承 `AssetRef<Mesh>`（只存 `AssetId` 与 `hint`，严禁塞运行期 `Mesh*` 成员），内建几何体经 `"builtin"` 解码器接入 `PrimitiveMeshCache` 槽位。
   - 所有网格引用保存时必须写出可读 `hint`：6 个内建网格固定为 `"Builtin://Mesh/<Name>"`（如 `"Builtin://Mesh/Cube"`），模型子资产网格为 `"<源挂载路径>#Mesh/<Name>"`。
5. **克制迁移准则**：
   - 严禁按哈希批量生成材质文档；单次使用的独立参数几何体一律写成 `inPlace`；仅多实体真实共用的材质提取为具名 `.ya.material.json`。未到 P7 的 `ModelComponent` 实体（如 `HelloMaterial` 的 `Suzanne`、`Backpack`）保持原组件不动，严禁误删其材质组件。

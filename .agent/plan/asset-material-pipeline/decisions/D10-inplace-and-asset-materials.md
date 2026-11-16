# D10 材质槽同时支持就地（In-Place）材质与可复用材质资产

状态：accepted（2026-11-16 用户拍板）

## 背景与反例

当前引擎的材质是绑定在已注册着色器 `family`（`pbr`、`phong`、`unlit`）上的纯参数与纹理槽集合，不包含逐材质自定义 shader 图。

原 P4 计划要求把场景里所有基础几何体的材质一律外提为 `<项目>/Content/Materials/<family>_<hash>.ya.material.json`。实测 `HelloMaterial.scene.json` 的 78 个基础几何体中有 76 个是单次使用的独立参数样本（如 7×7 金属度/粗糙度球阵与各参数演示立方体），机械外提直接制造出 81 份带哈希名的 `.ya.material.json` 垃圾资产（每份 1.7 KB 默认空槽），既污染内容目录、违背契约 §7“禁止自动生成未经用户操作的原生文档”，又破坏单实体调参体验。

## 决定

1. **统一材质规格 `FMaterialSpec`**：`{family, parent?, values}`（其中 `values` 是相对该 `family` 的 `YA_REFLECT` 参数结构体的稀疏字段覆盖）是唯一材质数据定义。
   - **可复用材质资产（`.ya.material.json`）**：文档头 `{type: "material", version: 1, uuid}` + `FMaterialSpec`，仅在需要跨实体/跨场景复用、作为父材质模板、或从模型提取材质时创建。
   - **就地材质（In-Place Material）**：直接内嵌在组件材质槽中，无需落盘独立 `.ya.material.json`。
2. **统一材质槽 `FMaterialSlot`**：`MeshRendererComponent::materials`（及后续 `SkinnedMeshRendererComponent::materials`）的元素类型为 `FMaterialSlot`，JSON 表达无额外包装层，支持三种互斥形态：
   - 空槽：`{}`（走渲染器默认回退桶，如无材质白模场景）；
   - 资产引用：`{"uuid": "…", "hint": "…"}`（指向 `.ya.material.json` 或模型导入的 `material-v1` 子资产）；
   - 就地材质：`{"family": "pbr", "parent": {"uuid": "…"}, "values": {"metallic": 0.5, "roughness": 0.67}}`（`parent` 可选，`values` 只写非默认或显式覆盖的顶层反射字段）。
3. **单一真相复用**：就地材质与 `.ya.material.json` 共用同一套 `YA_REFLECT` family 参数 schema、`parent` 合成规则、GPU 材质编码、`AssetReferenceWalk` 引用扫描（通过通用 `FAssetReferenceFacet` 自动扫描就地槽内的 `parent` 与 `TextureSlot` 纹理 UUID）以及编辑器反射 `PropertyGraph` Inspector。
4. **迁移准则**：禁止按参数哈希批量生成 `<family>_<hash>.ya.material.json`。单实体独有的材质直接转为稀疏就地材质留在场景中；只有真正被多处复用的材质（如 `PerfLab` 光照场景里 64×3 个 `Caster_*` 共用的材质）才建具名 `.ya.material.json` 资产。

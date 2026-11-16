# 资源域（RES）

范围：资产元数据与身份注册表、依赖图与操作、CPU 导入与 Derived 缓存、产物解码、材质文档 schema、GPU 资源槽位运行时。
对应 target：`ya-resource-core`、`ya-resource-loader`、`ya-resource-runtime`（及 P7 新增的离线导入扩展 `ya-resource-import`）。
遵循规则与权限见 [README](../README.md)；依赖上界见 [system.md](../system.md) `SYS-DEP-04`。

---

## 条款

### RES-AUTH-01 资产身份与可读提示均以 AssetRegistry 为唯一权威

- 状态：提议
- 规则：
  - 资产 UUID 只由 `AssetRegistry`（经侧车、原生文档头或固定内建资产表）分配和解析；其他模块只持有 `AssetId`，不生成、不按路径推导身份。
  - 任何非空 `AssetRef<T>` 序列化落盘时必须携带由 `AssetRegistry` 刷新的可读 `hint`：独立资产为 `<Mount>://<rel>`，源资产子资产为 `<Mount>://<rel>#<Kind>/<Name>`，无文件引擎内建资产为 `Builtin://<Kind>/<Name>`。运行期解析只认 `uuid`，`hint` 仅用于人类/agent 溯源与缺资产诊断。
- 理由：裸 UUID 导致场景与预制体无法人工追查引用源头；多处生成身份或按路径解析会在移动、改名后漂移。
- 验证：test:AssetRegistry*；test:AssetDependencyScan*；review
- 偏差：
  - `ModelComponent` / `MeshSource`（P7 删除前遗留路径加载分支）。

### RES-AUTH-02 结构化元数据、导入设置与材质参数以 YA_REFLECT 为唯一 Schema

- 状态：提议
- 规则：
  - 导入器 `settings`、`DerivedCache` 清单（`current.json` / `manifest.json`）以及各材质 `family` 的参数结构必须定义为 C++ `YA_REFLECT` 结构体，序列化、默认值比较、引用边扫描与编辑器属性面板均直接消费该反射类型。
  - 禁止在业务模块自建平行的 JSON 字段白名单表、手写字段级序列化分支或小型类型枚举（如 `EMaterialValueKind`）；禁止在运行期组件或材质槽中用无类型 `nlohmann::json` 充当已注册 schema 的参数存储。
- 理由：平行字段表必然导致序列化、依赖扫描与 Inspector 属性编辑三处脱节（历史反例：`356b7acfe` 手写 `DerivedCache` JSON 解析及 P4 初稿 `nlohmann::json values` 黑盒）。
- 验证：test:DerivedCacheTest*；test:MaterialDocumentTest*；review
- 偏差：无（P4 工作区正在按 [D10](../../plan/asset-material-pipeline/decisions/D10-inplace-and-asset-materials.md) 收口）。
- 关联：CORE-EXT-01

### RES-PROTO-01 AssetRef<T> 只存身份与提示，资源槽获取统一经解码器或文档仓

- 状态：提议
- 规则：
  - `AssetRef<T>` 子类只持有 `AssetId` 与 `hint` 字符串，严禁在引用值类型内缓存运行期资源指针、句柄或几何枚举（如 `mutable Mesh*`）。
  - 原生文档类型（`AssetTypeDesc::isDocument == true`）统一经 `AssetTypeRegistry::registerDocument` 与 `IDocumentAssetStore` 加载，不写无意义的 `Derived/` 产物；非文档资产统一经 `AssetDecoderRegistry` 按产物 `format` 返回类型擦除的 `AssetSlotHandle`，解析器禁止按具体资产类型名（如 `Texture`、`Model`、`Mesh`）写 `if-else` 分支。
- 理由：在 `AssetRef` 子类私藏指针或按类型名分支会把每种新子资产（如 P6 的 `glb-v1` 网格、蒙皮、动画）变成跨层霰弹式修改。
- 验证：test:DocumentAssetOpenClosedTest*；test:AssetDecoderGateTest*；review
- 偏差：
  - `Model` 在 P7 迁移前仍保留过渡期无导入器源类型解码器。

### RES-PROTO-02 已注册导入器的资产在开发态严禁静默回退读取源文件

- 状态：提议
- 规则：
  - 凡在 `AssetImporterRegistry` 注册了导入器的资产类型，开发态加载必须命中最新 `buildKey` 的 `Derived` 产物；当 `Derived` 缺失或输入摘要过期时，必须记录明确错误（提示运行 `./ya asset import`）并绑定标准回退占位资源（如纹理绑定 `TextureLibrary::get().getCheckerboardTexture()`），严禁静默穿透回源文件加载。
  - 打包态 `AssetRegistry::loadFromManifest` 必须保留清单中的产物 `format` 与 `entry` 并走同一套 `format` 解码器。
- 理由：静默回退源图会掩盖导入链断裂与设置失效，造成开发态看似正常、打包后崩溃或画面不一致（历史反例：`267adb67e` `_typeDecoders` 穿透漏洞，已于 `9cd5bf3ee` 修复）。
- 验证：test:AssetDecoderGateTest*；review
- 偏差：无（核对于 `9cd5bf3ee`）。

### RES-DEP-01 离线重型源格式转换与游戏运行时隔离

- 状态：提议
- 规则：
  - `Assimp` 等重型离线源模型转换器只允许存在于工具与编辑器专用导入 target（`ya-resource-import`），只由 `ya-asset` 与 `ya-game-editor` 链接；`ya-resource-runtime` 与 `ya-game-runtime` 严禁链接 `assimp`，运行期模型解码只消费规范化 `glb-v1`、`material-v1`、`prefab-v1` 产物。
- 理由：保持游戏运行时与发布包体积最小、跨平台可复现，消除运行期解析任意第三方源模型的安全与性能负担。
- 验证：lint:target-deps（待接入）；review
- 偏差：
  - `ya-resource-loader` 当前仍包含 `Model/AssimpImporter.cpp` 并被运行时传递链接（计划于 P7 拆入 `Resource/Import` 并移除旧 `Model` 链）。
- 关联：SYS-DEP-04

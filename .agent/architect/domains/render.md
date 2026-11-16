# 渲染域（RENDER）

范围：渲染资源、渲染图、2D 与 3D 渲染、材质运行时与世界到渲染的提取适配。
对应 target：`ya-render-resources`、`ya-render-graph`、`ya-render-2d`、`ya-render-3d`、`ya-render-ecs-adapters`。
遵循规则与权限见 [README](../README.md)；依赖上界见 [system.md](../system.md) `SYS-DEP-01`、`SYS-DEP-03`。

---

## 条款

### RENDER-AUTH-01 共享材质资产复用单一运行时 Material 实例，原地材质按槽独立持有

- 状态：提议
- 规则：
  - `FMaterialSlot` 同时持有 `MaterialAssetRef asset` 与强类型 `FInPlaceMaterial inPlace`：当 `asset` 非空时，所有引用同一材质资产 `AssetId`（且文档代数一致）的渲染组件必须绑定同一个运行时 `Material*` 实例（拥有相同 `materialIndex` 以参与渲染排序合批）；当 `asset` 为空时，由该槽位私有的 `inPlace` 参数实例生成独立 `Material*`。
  - 旧的按着色模型拆分的 `PBRMaterialComponent`、`PhongMaterialComponent`、`UnlitMaterialComponent` 不再用于新迁移的 `MeshRendererComponent` / `SkinnedMeshRendererComponent`，并在 P7 随 `ModelComponent` 一并移除。
- 理由：若共享材质资产仍按实体各自创建 `Material*`，同材质物体将拿到不同 `materialIndex` 导致合批失效；拆分多个材质组件则阻碍单字段预制体覆盖与组件内切换着色模型。
- 验证：test:MaterialDocumentTest*；review
- 偏差：
  - P7 完成模型与地形迁移前，`ModelComponent` 与 `TerrainComponent` 暂留旧材质组件路径。
- 关联：RES-AUTH-02、WORLD-AUTH-02

### RENDER-EXT-01 着色器材质参数布局以 Slang 生成头为唯一 GPU 权威

- 状态：提议
- 规则：
  - 各材质 `family`（如 `pbr`、`phong`、`unlit`）在 `Resource/Core` 只登记反射参数类型 `type_index_t` 与生命周期操作，GPU `Material*` 编码器只在 `Render3D` 的编码器注册表中登记，`RES` 不反向依赖 `RENDER`。
  - C++ 侧上传给 GPU 的材质常量缓冲（如 `PBRParamsData`）与纹理绑定槽位以 `Engine/Shader/Slang/Generated/` 生成头为唯一权威，禁止在 C++ 手写镜像 UBO/push-constant 结构体。
- 理由：防止 CPU/GPU 内存对齐错位（std140/std430）与跨模块循环依赖。
- 验证：test:MaterialDocumentTest*；review
- 偏差：无。
- 关联：SYS-DEP-04

### RENDER-PROTO-01 材质与网格槽切换不得在飞行帧命令录制期直接销毁 GPU 资源

- 状态：提议
- 规则：
  - 当组件切换 `MaterialAssetRef`、切换 `inPlace.family`、移除材质槽或热重载材质/网格导致旧 `Material*` 或 GPU 缓冲不再被当前实体引用时，必须经 `MaterialFactory` / 帧延迟退休队列在飞行帧完成后回收，严禁在提取或录制中途直接销毁仍可能被在途命令缓冲引用的描述符或缓冲。
- 理由：Vulkan 在途帧仍在读取描述符集与缓冲，立即销毁会触发校验层错误或设备丢失（use-after-free）。
- 验证：review
- 偏差：无。

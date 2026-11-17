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

### RENDER-EXT-01 材质类型由着色器声明，C++ 只消费生成链的投影

- 状态：提议
- 规则：
  - 一个材质族的参数、纹理槽与默认值只在对应的 Slang 源里声明一次。`Engine/Shader/slang_gen_header.py` 由 reflection JSON 产出 C++ 结构、反射块、参数表（名字/类型/偏移/大小）与注册代码；C++ 侧禁止手写镜像结构、手写外部反射表或手写逐字段映射。
  - `Resource/Core` 只持有类型无关的文档模型（`family` + `name→value`），不定义任何具体族的参数结构体。
  - 上传 GPU 的常量缓冲以 `Engine/Shader/Slang/Generated/` 生成头为唯一布局权威。
- 理由：同一张参数表现在要声明四次（作者结构、UBO、反射表、逐字段拷贝）；任一处漂移都只在运行期表现为错值或对齐错误，编译期发现不了。
- 验证：review；test:MaterialDocumentTest*
- 偏差：
  - `Resource/Core/include/Resource/Core/Material/MaterialFamilies.h` 仍手写 `FPBRFamilyParams`、`FPhongFamilyParams`、`FUnlitFamilyParams`。
  - PBR 参数在 `DeferredRender/GBufferPass_PBR.slang` 与 `PBRForward.slang` 各声明一次，`ForwardViewLitPasses` 逐字段拷贝对齐两者。
  - `PhongMaterial.h` 与 `UnlitMaterial.h` 的 `ParamUBO` 仍是手写结构体，Slang 生成类型只以注释或 `static_assert` 存在。
  - `MaterialFamilyParams.cpp` 的三个 `applyFamilyParams` 逐字段拷贝。
- 关联：RES-AUTH-02、SYS-DEP-04

### RENDER-PROTO-01 材质与网格槽切换不得在飞行帧命令录制期直接销毁 GPU 资源

- 状态：提议
- 规则：
  - 当组件切换 `MaterialAssetRef`、切换 `inPlace.family`、移除材质槽或热重载材质/网格导致旧 `Material*` 或 GPU 缓冲不再被当前实体引用时，必须经 `MaterialFactory` / 帧延迟退休队列在飞行帧完成后回收，严禁在提取或录制中途直接销毁仍可能被在途命令缓冲引用的描述符或缓冲。
- 理由：Vulkan 在途帧仍在读取描述符集与缓冲，立即销毁会触发校验层错误或设备丢失（use-after-free）。
- 验证：review
- 偏差：无。

### RENDER-AUTH-02 材质族身份只由 MaterialType 分配，消费者不得按字符串重新认定

- 状态：提议
- 规则：
  - 每个材质族登记一个 `MaterialType`，携带分桶、纹理槽表、UBO 大小与默认值。创建、写参数、分桶路由、编辑器默认族与导入映射都按同一个 `MaterialType` 分派。
  - `RenderFrameExtractor`、编辑器与导入器不得出现 `family == "pbr"` 这类字符串分支，也不得写死族名默认值。新增一个族只允许新增 Slang 源与一次注册，应用层代码不变。
- 理由：同一个身份现在分散在参数类型表、创建表、写参数虚函数和提取器 if-else 四处；新增一个族要改三处应用层代码，扩展必须改消费方就不满足开闭。
- 验证：review
- 偏差：
  - `RenderFrameExtractor.cpp` 三处 `family == "pbr"/"phong"/"unlit"` 分支决定 draw bucket。
  - `MaterialFactory::createFamilyMaterial` 与 `Material::applyFamilyParams` 各自维护族名到实现的映射。
  - `EditorModule.cpp`、`AppAutomationControlService.cpp`、`RenderCompanionSpecs.cpp`、`ModelImportSettings.h` 写死族名默认值。
- 关联：RENDER-EXT-01、RENDER-AUTH-01

### RENDER-AUTH-03 文档是唯一写入方，运行时实例只读派生

- 状态：提议
- 规则：
  - 材质参数的写入方只有编辑命令与导入。提取、缓存与绑定只读文档与实例，不得回写文档，也不得维护与文档平行的第二套参数状态。
  - 变更检测只有一个权威：比较 `MaterialType` 参数表对应的实例字节，或使用类型提供的 `equals`。禁止把参数序列化成字符串当作第二套身份。
- 理由：缓存 key 与真实实例状态会漂移（绑定失败回退时靠手工恢复 key），表现为"参数改了却没重绑"或反之。
- 验证：review
- 偏差：
  - `MaterialRuntimeCache` 同时维护 `asset:<uuid>:<序列化参数>` 与 `asset:<uuid>` 两套 key。
- 关联：RENDER-AUTH-01、RES-AUTH-02

### RENDER-INV-01 族参数读取必须经过类型校验

- 状态：提议
- 规则：
  - 读取族参数必须校验 `family` 与参数实际类型一致，类型不符返回空，不得 `static_cast` 后返回非空指针。运行时写参数按 `MaterialType` 的参数表偏移进行。
- 理由：`paramsAs<T>()` 是无校验 `static_cast`，错误族读取会拿到合法指针配错误值，编译期与测试都发现不了。
- 验证：review；test:MaterialDocumentTest*
- 偏差：
  - `FInPlaceMaterial::paramsAs<T>()` 直接 `static_cast`，没有类型一致性检查。
- 关联：RENDER-EXT-01

### RENDER-AUTH-04 材质槽来源必须二选一，运行时只有一条实例构造路径

- 状态：提议
- 规则：
  - `FMaterialSlot` 的来源只有一种解释：引用材质资产（`asset`）或在槽内给出参数（`inPlace`）。两者不得同时非空；序列化读到并存必须报错，不得静默择一。
  - 运行时把三种形态归一成一个实例：`base`（材质文档或家族默认）+ 覆盖参数。纯资产、纯内嵌、继承覆盖都走同一条构造路径、用同一个身份。
- 理由：M2 之前 `composeOnly` 在两者并存时由 `asset` 优先、`inPlace` 被静默丢弃，而序列化允许两个字段并存，于是能写出一个运行时不认的组合；`asset` 与"继承覆盖"本质都是"以文档为父的实例"，却分成 `asset:<uuid>:` 与 `inline:` 两套 key。
- 验证：test:MaterialDocumentTest*；review
- 偏差：
  - 通用 facet 反序列化（`ReflectionSerializer`）吞掉槽位读取抛出的异常并跳过该元素，文档整体仍加载；只有 `walkMaterialSlotReferences` 与资产校验判该文档非法。
  - 内存态并存槽位仍可构造，按"资产为基、内嵌为覆盖"合成且不共享实例；文档形态的并存已被拒绝。
  - 缓存仍是 `asset:<uuid>:` 与 `inline:` 两套 key 前缀，key 由合成同一函数产出（M5 归并）。
- 关联：RENDER-AUTH-01、RENDER-AUTH-03、RES-AUTH-02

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

### RENDER-AUTH-02 渲染资源只有 ImageResource 一种对象

- 状态：目标（批准 2026-11-29）
- 规则：
  - 任何可采样、可作为渲染目标或被回读的图像，在渲染域与 RHI 的公开词汇里只有一个对象类型：`ImageResource`（`image` + `defaultView` + 保留视图 + `label`，由 `createImageResource` 创建）。
  - `RenderTarget` 只是**声明**（`RenderTargetSpec`：一组附件、extent、samples、swapchain 标记、在飞帧数），不持有句柄、没有生命周期。“作为渲染目标”是用途与 pass 附件关系，不是另一种资源类型。
  - `Texture` 只是**采样视图**（在 `ImageResource` 之上绑定采样方式），不拥有存储。
  - 后端对象（GL FBO、`VkFramebuffer`、dynamic rendering 的附件描述）是派生实现，不进入跨层词汇；其缓存的键是附件 `ImageResource` 身份与 extent。
  - 禁止与 `ImageResource` 等价的平行包装类型：不得新增只转发 getter 的资源类型；`RenderTexture` 在迁移完成后删除，并由 lint 拦截其再次出现。
- 理由：同一张可渲染图像在统一前有 `ImageResource`、`RenderTexture`、`Texture`、`RenderTarget` 四个名字，读者要沿三层转发才能确认“这到底是什么”，每多一层包装就多一处寿命与失效的歧义，后端缓存键也失去唯一来源。统一后上层只回答三件事：资源是什么、视图怎么读、声明怎么组合。
- 验证：review；lint:render-resource-vocabulary（`Engine/Source` 内出现 `RenderTexture` 即红，`Texture` 的存储创建与 `createImage` 只允许创建主人，`STORAGE_LEGACY` 已清空）；test:ImageResource*
- 偏差：无。
- 关联：RENDER-EXT-01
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

## 渲染档位与设备能力（提议 2026-11-21）

分层：RHI 是驱动 seam（Vulkan 1.4 是唯一在维护的主实现，能力由 `RenderCapabilities` 单点查询）；
其上是共享层（渲染图、资源、pass、材质与着色器接口）；最上层是**档位 profile**（frontier / compatible 等），
只决定「跑哪些 pass、用哪些着色器变体、什么分辨率与格式」。分叉只允许出现在这一层。

### RENDER-RESP-01 档位只在上层选择，底层数据契约不因档位分叉

- 状态：目标（批准 2026-11-29）
- 规则：RHI 契约与共享层的资源形态、描述符模型、渲染图接口对所有档位一致；一个档位差异不得改变
  资源的 layout、描述符的数量或绑定索引、pass 的输入输出签名。档位只能选择 pass 集合、shader 变体、
  分辨率与格式。
- 理由：单张 shadow atlas 同时服务三种阴影类，结果既撞 16 sampler 上限（17/19）又让 cascade 层被
  静默别名；同一份数据被档位需求塑形，就是多重真相。
- 验证：review；新增档位时 diff 只允许出现在 profile 表与 pass 集合。
- 偏差：无。Vulkan 与 GL 两档共用同一套 RHI 契约，差异只在 pass 集合与 shader 变体。

### RENDER-DEP-01 共享层不得含后端或档位判断

- 状态：目标（批准 2026-11-29）
- 规则：共享层的 pass、渲染图与资源代码里不出现 `#if` 平台/tier 宏，也不出现按后端或档位分支的运行时
  `if`。设备缺少某项能力时，判据只能来自 `RenderCapabilities` 的一次查询，并在构造期决定用哪条
  pass/变体。
- 理由：旧树的隐式 tier 分支（静态宏 + 运行时判断）让同一份代码在两条路径上各自漂移，且只在最不方便
  的时机暴露；能力查询集中到一处才能被测试和打印。
- 验证：review；grep 共享层无 `EMSCRIPTEN\|WEBGL\|GLES\|TIER` 与后端名。
- 偏差：WebGL2 档位尚未落地（wasm 环境见 [`wasm-capability-gate`](../../skills/ya-build/references/wasm-capability-gate.md)）；GL 档位已随后端落地。共享层 grep `EMSCRIPTEN|WEBGL|GLES|TIER` 与后端名无命中。

### RENDER-EXT-02 新档位通过 profile 表接入，不改既有 pass

- 状态：目标（批准 2026-11-29）
- 规则：新增档位等于新增一行 profile（pass 集合 + 变体 + 格式/分辨率）加必要的独立 pass 实现；
  不得在既有共享 pass 里原地加档位分支。
- 理由：Godot 的 renderer（forward_plus/mobile/gl_compatibility）共用 RenderingDevice 与资源导入，
  差异收敛在 renderer 与 shader 变体；本项目沿用同一形状。
- 验证：review。
- 偏差：无。GL 档位的 pass 集合按本条款以 profile 行接入。

### RENDER-EXT-03 采样原语是档位变体，共享层只共享阴影因子的数学与数据

- 状态：目标（批准 2026-11-29）
- 规则：共享 shader 里对 shadow 采样原语的访问只能出现在每个着色器的一个具名函数里
  （frontier：`SamplerCubeArray` + w 选 cube；compatible：逐面或常量索引）。共享层不得假定
  sampler 数组可动态索引，也不得假定存在 cube array；档位变体替换这个函数，调用点不动。
- 理由：GLES3/WebGL2 没有 `samplerCubeArray`，GLSL ES 对 sampler 数组只接受常量索引——这类
  差异若散落在共享代码里，就要改很多调用点、写起来很怪（用户 2026-11-21 的观察）。
- 验证：review；新增采样点必须调用该具名函数。
- 偏差：frontier 侧的 `sampleShadowCubeArray` 已在 LightPass/PhongLit/PBRForward 收敛；compatible 侧的具名函数尚未落地（等 P5 能力位与变体）。

### RENDER-INV-02 视口朝向由被写目标决定，且只在一处实现

- 状态：目标（批准 2026-11-26）
- 规则：
  - 一个 pass 写入“屏幕朝向”的目标（颜色流、G-buffer、ViewOverlay、SSAO 这类会被同尺寸
    屏幕空间 pass 采样的图像）时，视口必须与引擎的颜色流朝向一致：纵向反向
    （`y = height, height = -height`），scissor 保持正向。
  - 该翻转只能通过 `RHI/Core/RenderingInfoUtils.h` 的 `setViewportAndScissor` 表达，
    pass 不得自己拼 `setViewport` 的 y/height，也不得另记一份同尺寸 scissor。目标与屏幕
    朝向无关时（阴影图、cube map、LUT、bloom 中间层）同样调用它并传 `false`，让“不需要
    翻转”也是一个显式决定。
  - 全屏 pass 若改为在 shader 内翻转采样 uv（`reverseY`），它就不属于本条；两种写法不得
    同时出现在同一个 pass 的同一路输出上。
- 理由：翻转是后端约定的单一事实，散在每个 pass 里手写时，漏写不会报错，只会让该 pass 写到
  图像的另一半、其余部分保留清屏值，表现为画面里一条水平分界（SSAO 的实际症状）。
- 验证：lint:render-viewport（全仓库零豁免）；review
- 偏差：无。
- 关联：RENDER-DEP-01

## 屏幕空间反射（提议 2026-12-11）

### RENDER-INV-03 反射率按材质金属度取 F0，不把金属当介电体

- 状态：提议（2026-12-11）
- 规则：
  - SSR 计算反射权重时，表面近法线反射率必须由 GBuffer 的 metallic 与 albedo 推导
    （`F0 = lerp(0.04, albedo, metallic)`），不得对所有材质统一使用介电常量（当前为 0.05）。
  - SSR 的输入集合必须携带 metallic（RT2 的 b 通道或等价材质输入）；输入缺失时按非金属
    处理，不得假装成镜面。
- 理由：金属镜面地板在正常强度设置下只拿到约 5% 反射权重，验收场景的倒影肉眼近乎不可见；
  把介电 F0 用在金属上，会让“镜面地板”这一类验收在参数正确时也不可达。
- 验证：review；实现后以 `SSRReflection` 场景 intensity=3.0 的 on/off A/B 与倒影区域占比为
  判据，并补对应 test。
- 偏差：当前 `Engine/Shader/Slang/ScreenSpace/SSR.slang` 的
  `fresnel = lerp(0.05, 1.0, ...)` 不读 metallic；`SSRStage::writeInputDescriptors`
  只绑定 sceneColor/normal/depth/surface。
- 关联：RENDER-INV-02；台账 `119` 的验收场景。



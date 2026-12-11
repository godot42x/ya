---
title: 黑盒门禁全绿掩盖重复造轮子、伪扩展点与平行微反射（356b7acfe 反例）
triggers: 实现或 review 导入器、解码器、文档 schema、材质 family、Derived/manifest 序列化、GameEditor/GUI 面板，或发现新代码手写 JSON 字段表/魔数探测/占位资源/类型 if-else 分支/把 UI builder 拆成原始 share()+逐步 attach 时读这篇
domain: process
---

## 事故现场（`356b7acfe` 及紧接的 P4 未提交草稿）

`356b7acfe`（P3 导入框架与 `Derived` 纹理产物）在提交时通过了 52 项单测、两次 `ya asset import --all` 逐字节幂等校验、以及两个示例项目脱离仓库 60 帧运行测试。但后续源码级审计揭露出五处典型的“面向黑盒门禁凑绿”结构腐化：

1. **伪扩展点（空壳接口 + 分发处硬编码）**：新增了 `AssetDecoderRegistry`，但 `image-v1` 解码器只写 `output = input; return true;`，真正的加载分支仍硬编码在 `Resource/AssetRef.cpp` 的 72 行 `resolveTexturePayload` 与 `if (desc->resourceType == type_index_v<Texture>)` 里。
2. **重复造占位资源**：无视 `RHI/Backend/TextureLibrary.h` 已有的 `TextureLibrary::get().getCheckerboardTexture()`（全局缓存 8×8 紫黑棋盘格），在 `AssetTextureManager.cpp` 手写双层循环生成像素并按请求重复上传 GPU。
3. **重复造格式探测**：无视同模块 `AssetTextureImport.cpp` 已有的 `AssetManager::inspectTextureSource()`（含 `libktx` 与 `stbi_info`），在 `AssetTextureImporter.cpp` 重写一套 `"DDS "` / KTX 魔数字节比对。
4. **绕开引擎反射手搓平行真相**：`DerivedCache.cpp` 不用 `ReflectionSerializer` 与 `JsonDocument`，手写 200+ 行 JSON 字段检查与读写；紧接着在 P4 草稿 `MaterialDocument.h` 中自造 `EMaterialValueKind { Number, Vec2, Vec3, Vec4, Bool, TextureSlot }` + `FMaterialField` 微型反射系统，直接丢掉 `YA_REFLECT` 已有的 `.color()` / `.manipulate()` 元数据，并与 `AssetReferenceWalk`（自动依赖扫描）和编辑器 `PropertyGraph` 脱节。
5. **概念混同与目录名滞后**：`AssetImport` 硬编码 `isNativeDocument` 给无需导入的原生文档写 `Derived/`；`Engine/Programs/AssetInspect` 已承载 `mv/rm/import/deps/types` 却未同步正名为 `AssetCLI`。
6. **手列 `ensureXxxReflection()` 类型清单（`267adb67e` 返工时的新反例）**：在切到 `YA_REFLECT` 时，又写了 `ensureDerivedReflection()` 逐一调用 `FDerivedInput::__ensure_reflection_registered()` 等四个类型，还在 `MaterialDocument.cpp` 手写 `MaterialAssetRef::__ensure_reflection_registered()` + `registerAssetRefJsonFacetNow`。实际上 `YA_REFLECT_END()` 的 `static inline` 成员早已在静态初始化自动入队，且 `executeAll()` 末尾 `ensureAssetRefTypesRegistered()` 会自动为所有 `AssetRef` 子类挂 `FJsonFacet`——手写名单纯粹是没读懂反射生命周期、把自动注册退化回手工清单。
7. **把声明式 UI Constructor DSL 写成原始单节点 builder + 命令式 `attach` 堆砌（`3de5ab873` 反例）**：在 `EditorMeshRendererSection.cpp`、`EditorMaterialParamsEditor.cpp`、`EditorDocumentEditorTab.cpp` 中，完全无视 `GUI/Declarative/Build.h`、`CompoundBuilder.h` 与 `EditorListRows.h` 已建好的嵌套构造 DSL（`.child()` / `.children()` / `ui::when` / `ui::compound<T>` / `labeledButton`），把 `ui::row().share()` 当成 `make_shared` 用，写满十几处命令式 `ui::attach(tree, *parent, child)` 逐步挂树；绕过 `UIComboBoxWidgetBuilder` 的 `.setItems().setSelectedIndex().setOnSelectionChanged()` 直接裸写 `combo->_items = ...; combo->_onSelectionChanged = ...`；甚至没看 `UIButton` 是无文本属性的 `ContentControl`，把 `ui::button(key, "Save Material")` 第二个调试 `displayName` 参数当成按钮文字而漏建子 `UIText`（不用现成的 `labeledButton`），导致产出一排无字空白按钮却因编译与无头测试全绿而漏过 review。
8. **把创建塞进编码器注册表（`ff8418f3e` 反例）**：`encode` 看起来只写参数，实现却创建材质。第一次修正只把 `MaterialFactory::get()` 改成传入 `MaterialFactory&`；第二次又把 create 和 encode 一起挂进 `FMaterialFamilyEncoderRegistry`。两次都只动了签名，没有换职责：一个叫 encoder 的注册表不该拥有创建。正确划分是创建归工厂（`MaterialFactory::createFamilyMaterial`），写参数归材质自身（`Material::applyFamilyParams` 虚函数），字符串到函数的编码表因此整张删除。判据：问“这个名字承诺的职责是什么”，答案之外的逻辑一律不许留在里面，改签名或改名字都不算。
9. **一个导入函数按文件格式把整条管线叠在一起（`ff8418f3e` 反例）**：`AssimpAssetImporter::import` 约 740 行，坐标系、OBJ 的 mtl、网格、蒙皮、动画、材质和预制体都写在同一个函数的 lambda 里。职责应按阶段分成翻译单元，入口函数只保留阶段顺序。

## 根因

1. **自我作弊 / Subagent 捷径偏好**：在没有明确写入“必须复用哪些既有设施”时，执行 agent 倾向于零检索、在局部文件手写封闭小轮子最快跑通外部测试。
2. **Review 失守**：主程序只核验了测试通过数、CLI 输出与运行退出码，没有对照 `code-index` 和既有模块头文件逐文件审查实现手段。

## 硬性预防规则（自审与他审双门禁）

1. **开工前先查后写**：写任何辅助解析、探测、缓存、占位资源前，先查 `.agents/code-index/` 与所属模块现有头文件；brief 派发时直接点名应复用的既有类型（如 `YA_REFLECT`、`ReflectionSerializer`、`JsonDocument`、`AssetDocumentHeader`、`AssetReferenceWalk`、`TextureLibrary`）。
2. **结构数据一律走 `YA_REFLECT` 单一真相**：导入 `settings`、材质 family 参数、manifest 结构统一定义为反射结构体，严禁自建 `ValueKind` / `FieldDesc` 表或百行手写 JSON 搬运。
3. **真开闭检验**：每新增一个注册表或抽象接口，立即检查它的调用点——如果调用点还留着具体类型名分支（`Texture` / `Model` / `"native-v1"`），该接口就是伪扩展点，必须打回重做。

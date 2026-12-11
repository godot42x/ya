# 模型导入 / cook / 子资产身份：现有缺陷

Status: **活跃**（缺陷可复现、指向具体符号；修法与形状未定，本文件不写方案）

2026-11-06。起因：用户问"能不能要求所有 imported 与 cooked 都是 glTF"、"ModelComponent 是否不该承担分类导入"。
梳理结论：复杂度不在格式，而在**同一份内容有三条互不相通的链路**——开发态直接读源、cook 另跑一次转换、
打包再按后缀判定。每条都能复现。


## D1 cook 与运行时不是同一条导入链

- `Engine/Programs/AssetInspect/Cook.cpp` 用 **Assimp**（`aiProcess_Triangulate | aiProcess_LimitBoneWeights`）重新导出 `glb2`；
  运行时/编辑器读 glTF 走 **TinyGLTF**（`Resource/Import/Model/BuiltinImporters.cpp` 的 dispatch 优先 glTF）。
- 后果：同一源文件"编辑器里看到的"与"包里跑出来的"可能是两份语义（三角化策略、骨骼权重上限、节点变换折叠）。
  这不是精度问题，是**两个解读者**。
- cook 完全不看 `AssetMeta`（`.ya-meta.json`）或任何导入选择：只读字节、导出字节。

## D2 打包器把 `.glb/.gltf` 一律判为"本构建读不了的源模型"，而派生载荷恰好也是 `.glb`

- `Script/ya_tools/package/bundle.py` 的 `_SOURCE_MODEL_SUFFIXES` 含 `.gltf`、`.glb`、`.bin`、`.mtl`；`_web_prune_allow_set` 命中即 `SystemExit`。
- 实测（不构建、直接调函数）：`_source_model_references({"Derived/Monkey.b78bfdf281f30515.glb", "Content/Models/Monkey.glb", "Content/Models/Hero.gltf"})`
  → **三个全部命中**。今天任何"把 cook 产物打进包"的路径都会被自己的规则拒绝。
- 该规则的注释仍写"shipped build has no model importer"，而这个前提已被 `f2e79618e` 推翻（运行时已链 glTF 读取器）。

## D3 同一扩展名，两种身份，只能靠目录区分

- `Content/**.glb`：**源资产**（进 VCS、可被 sidecar 描述、TinyGLTF 直接读）；
- `Derived/<stem>.<hash>.glb`：内容寻址缓存（不进 VCS、可重建）；
- 两者字节格式相同，唯一区分是目录。任何按后缀判断的代码（D2 就是）都会混淆两者。
- 直接后果：`Example/HelloMaterial/Content/Models/Monkey.glb` 是**源资产**，但上一轮被当成"cook 产物"提交并写成"验收达成"。

## D4 子资产没有身份：mesh / 骨架 / 动画不能被独立引用

- `Core/Common/AssetRef.h` 的 `MeshRef::rebind()` 是空实现，注释写明 "meshes are not standalone assets"，`_handle` 永远为空，
  带路径的 `MeshRef` 直接读作 Failed。
- 实际寻址靠"模型内名字"：`Render3D/ECS/Component/Mesh/MeshSource.h` 的 `_sourceModelPath + _meshName`；
  `ECS/Systems/SkeletonAnimatorComponent.h` 的 `_sourceModelPath + _meshName + _skeletonName + _clipIndex/_clipPath`。
- 后果：**引用一个 mesh 必须带上整个模型文件**，包体按"整个模型"粒度，无法给单个 mesh 设独立导入参数。

## D5 运行时仍在解析模型容器（不是网格载荷）

- `Resource/Model.cpp` 的 `ImportedModelData::decode` 调导入器解析容器，`createModel` 再建 GPU mesh；
  `Render/Adapters/ModelInstantiationSystem.cpp` 的 `instantiateModel` 在运行时按 `model->getMeshCount()` 展开子实体。
- 这解释了 `f2e79618e` 为什么必须把 glTF 读取器拆给运行时：不是"想读 glTF"，而是**没有它一个 mesh 也建不出来**。

## D6 上一轮的验收结论是错的

- `progress.md` 的「验收达成：只引用烘焙产物也能显示模型」实际跑的是**开发树**里的 `--scene`，读的是 `Content:Models/Monkey.glb`
  ——一个**源**资产；既没有打包，也没有证明"源文件不在包里"。
- 正确状态：AP-02 的 cook/verify/ci 有，**包内验收未做**。

## D7 统一到 glTF 之前，glTF 侧的能力缺口是硬前提

`Resource/Gltf/Model/GltfImporter.cpp` 现状：

- `CUBICSPLINE` 插值的动画**直接报错并跳过整条 clip**；
- `weights`/morph 通道 warn 后跳过该通道；
- 不检查 `extensionsRequired`（未知必需扩展被当作可用）；
- 动画帧率由关键帧时间**推导**（文件不声明），跨工具导出结果不稳定。

若形状是"所有导入都产出 glTF"，以上四项从"可选支持"变成**要么实现、要么在 cook 阶段失败并点名**。

## D8 sidecar 仍不存在

- `../plan/archive/asset-pipeline/plan.md` AP-03 要求 `*.asset.json` 决定导入选择；实测全树 `*.asset.json` 为 **0**，无读取器；
- 现有的是 `Resource/Core/Meta/AssetMeta.h`（`<asset>.ya-meta.json`，加载期属性如 colorSpace/generateMips），**不是**导入选择。

## D9 lock 归属未定

- `Cook.cpp` 写 `Assets.lock.json` 到 `--project-root`，`Script/ya_cli/commands.py` 的 `_ci_asset_lock` 读仓库根；
- 单项目时一致，Engine + Example 共存或一个仓库多个项目时没有唯一答案。

## 怎么观察（不依赖单测）

1. 直接调 `_source_model_references` 看 `Derived/*.glb` 是否被判违规（D2，一条命令）；
2. `find . -name "*.asset.json"` 与 `grep -r "asset.json" Engine/Source`（D8）；
3. 对带 `CUBICSPLINE` 的 glTF 跑 `./ya asset inspect`（D7）；
4. 打包 HelloMaterial 的 web 包（D2/D4/D5 会同时暴露）。

## 未决问题（只列形状，不写方案）

1. "导入产出 glTF 载荷、运行时只读 glTF"是否成立？若成立，**cook 与 import 是不是同一个动作**（当前是两个解读者）；
2. mesh / 骨架 / 动画是否需要**独立身份**（单独引用、单独 cook、单独设导入参数），还是"模型内名字"就够；
3. 若需要独立身份，它落在**同一份 glTF 内的寻址**（现有 `AssetAddress` 的 `Name#N` 已能表达），还是另一种文档——
   注意 `../plan/archive/asset-pipeline/plan.md` 已否决"自定义二进制容器"，这条否决仍然有效。

## 业界对照（事实，取自官方文档）

| 引擎 | 一个源文件的导入产物 | 运行时是否展开 |
| --- | --- | --- |
| **UE** | 每个 mesh 一个资产：`StaticMesh` / `SkeletalMesh` + `USkeleton` + `AnimSequence`；源文件只出现在导入器里 | 否。组件直接引用已导入的资产 |
| **Unity** | 一个模型文件产出**多个资产**；「the main imported object is a **model prefab**... there are also several **mesh objects** that the model prefab references」（Model Import Settings） | 否。场景里放的是 prefab 实例 |
| **Godot** | `ResourceImporterScene`「Imports a glTF, FBX, COLLADA, or Blender 3D scene」，并可选「extracting individual meshes or materials to files」 | 否。实例化的是导入后的场景/资源 |

共同点只有一条，但恰好是我们缺的：**导入在编辑期把"文件"变成"资产/文档"，运行时只实例化文档**。
没有引擎在运行时"展开一个模型文件"——那正是 `ModelComponent` + `ModelInstantiationSystem` 现在做的事。

## 候选形状与代价（**未定**，只列取舍，不写实现）

| 形状 | 直接消掉的缺陷 | 代价 / 风险 |
| --- | --- | --- |
| A. 导入产出"文档"（模型 = 已带节点树与材质映射的 Fragment/场景），实例化走现有 prefab 机制 | D4（子资产无身份）、D5（运行时解析容器）；`ModelComponent` / `ModelInstantiationSystem` 可整体退场 | 每个用到的模型都多一份文档；导入步骤必须能生成文档（当前没有） |
| B. 导入产出"每 mesh 一个资产"（UE 式） | D4；引用粒度最细 | 一份模型拆成 N 个文件，引用与打包碎片化；材质/骨架要去哪、节点树归谁，都要另定 |
| C. 维持模型内名字（现状）+ 只统一 glTF 载荷 | D1（两个解读者） | D4/D5 原样留着：包体仍按整模型、运行时仍展开 |

三者不是互斥：C 是 A/B 的前置（先统一读取器），A 与 B 的差别是"**mesh 是文档内的子项，还是独立文件**"。

## 身份规则（这一条与形状无关，先说清）

一个文件是"源"还是"派生"，只能由**位置 + 清单**决定，**不能由后缀决定**：

- `Content/**` = 源资产（进 VCS、可被导入设置描述、场景可以引用）；
- `Derived/**` = 缓存（不进 VCS、按内容 hash 命名、**场景不得引用**）；
- 因此打包器判断"能不能发"的依据是**引用闭包里有没有不可读的源**，而不是"后缀像不像源模型"（D2 的根因）。

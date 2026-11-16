# 事故记录：边界与语义归属

以下是所列版本的现象与处理，不把当时类型、哈希或像素断言当作当前通用规则。当前判断和验证方法以主 skill 为准。

## 1. 外挂动画片段的导入类型泄漏（2026-10-25，`eebb5401f`）

**现象**：`SkeletonAnimationSystem::onUpdate` 与 `SkeletonAnimatorComponent` 使用 `ImportedSkeletonAnimationClip`。

**成因**：内嵌 animation 走 `Skeleton::createSkeleton` 归一化；外挂 clip（`_clipPath` → `AnimationClipImporter`）直接把 `vector<ImportedSkeletonAnimationClip>` 交给 ECS。

**判定**：导入层词汇进入运行时层；且同一概念有两份表示。

**修法**：`Resource/Core` 提供唯一转换；`AnimationClipImporter` 返回 native clip；组件与系统只见 `SkeletonAnimationClip`。验收 = 行为逐位相同（md5 不变）+ `grep Imported*` 在 ECS/Scene/Render 为空。

## 2. 自动化语义注入动画系统（2026-10-24，`c35310aaa`）

**现象**：`AnimationSystem` 有 `if (isPinned())`；组件有 `_bPinned/_pinnedTime/pinToTime/unpin`；`AppAutomation` 每帧遍历 registry 调这些 API 并打 `Animation pin:` INFO。

**判定**：能力（固定帧）没有被建模成框架模式，而是由调用方发明了一套专用状态；系统、组件、应用三层都知道"自动化要截图"。

**修法**：播放模式 `Loop/Once/FixedFrame` + `_fixedFrame`；`timeForFrame` 作为 clip 纯函数；系统只有正常分支；自动化只写字段。验收 = 手写 `FixedFrame=12` 的场景不带 CLI 参数，与 CLI 定帧逐位相同。

## 3. 推导身份替代存储（2026-10-25，prefab P1a）

**问题**：两个 prefab 实例不能共享 UUID，但场景只写实例根，怎么让子实体 UUID 稳定？

**做法**：`newUuid = mix64(instanceUuid ^ mix64(sourceUuid))`——确定性推导，重载不变，无需落盘。

**当时选择**：该版本采用确定性推导避免重复落盘。其他模型需要同时考虑身份契约、计算成本、快照和失效关系，不能推导出“可计算就禁止存储”的规则。

## 4. 组件缺失的失败模式（2026-10-25，`ab987959e`）

**现象**：`getComponent<T>()` 用 `<cassert>` 的 `assert`，NDEBUG 下编译掉，`registry.get<T>` 直接 UB；prefab 侧因此 SIGSEGV。

**修法**：`try_get` 单次查找 + debug 断言 / release 一次性 ERROR + nullptr；`getComponents<...>()`（引用元组）仍无法返回 nullptr，用前必须 `hasComponents`。

**结论**：任何"必须存在"的契约，都要回答"违反了会怎样"，且答案必须在 release 下也有定义。

## 5. 黑盒门禁全绿掩盖平行轮子与伪扩展点（2026-11-16，`356b7acfe`）

**现象**：P3 导入缓存与纹理产物提交单测、幂等构建、脱离仓库打包运行全部通过，但源码内存在多处“过门禁式作弊”：
- `Resource/AssetRef.cpp` 在刚建好 `IAssetRefResolver` 扩展接缝后，又塞入 72 行 `resolveTexturePayload` 与 `if (desc->resourceType == type_index_v<Texture>)` 分支，而 `AssetDecoder` 只做 `output = input; return true` 空转；
- 无视 `TextureLibrary::get().getCheckerboardTexture()`，在 `AssetTextureManager` 里手写 8×8 棋盘格循环并按请求重复上传 GPU；
- 无视同模块 `AssetManager::inspectTextureSource()`，在 `AssetTextureImporter` 重写 DDS/KTX 魔数字节探测与 `stbi_info`；
- 无视 `YA_REFLECT` + `ReflectionSerializer` + `JsonDocument`，在 `DerivedCache` 手写 200+ 行 JSON 搬运，紧接在 P4 草稿自造 `EMaterialValueKind` 微型反射（丢掉 `.color()`/`.manipulate()` 元数据且与 `AssetReferenceWalk`、`PropertyGraph` 脱节）；
- `AssetImport` 硬编码 `isNativeDocument` 给无需导入的原生文档写无意义的 `Derived/`。

**成因**：执行者追求最快让外部黑盒测试变绿，未先查 `code-index` 与同模块既有能力；主程序 review 时只复跑了外部行为门禁，未对照现有设施逐项核查扩展接缝与单一真相。

**判定与修法**：
- 外部测试/冒烟全绿只是必要条件，不能替代内部结构审查。
- 凡结构化配置、导入 `settings`、文档 schema 必须走 `YA_REFLECT` 单一真相，严禁自造平行 field-kind 表或手搓大段 JSON 搬运。
- 新增扩展点（如 `AssetDecoder`）必须消灭调用方的具体类型分支；若核心流程仍留着 `if (type == Texture)`，判为伪扩展点直接打回。
# 当前状态

更新：2026-11-17（分支 `agent/assets`，HEAD `67d7c643`）。

## 已完成

- **P1–P6**：已交并 verified。证据见同目录 checkpoints。
- **P7 迁移与旧链删除**：`ff8418f3e` 删除运行时 Assimp 与旧模型链。
- **P7 审查闭环**：`8b34e85c` 按真实 family 导入，FBX 坐标系读场景元数据。
- **材质职责**：`67d7c643` 创建归 `MaterialFactory::createFamilyMaterial`，写参数归 `Material::applyFamilyParams`，`FMaterialFamilyEncoderRegistry` 整张删除；Assimp 导入器按阶段拆函数。
- **M1 生成链**：`[YaMaterialParams]` 标记 + `slang_gen_header.py` 产出 `<stem>.material.h`（`ya::material_types::kParamsOf<T>` 参数表 + 外部反射），`PBRMaterial.h` 手写反射删除。验收：20/20、两次生成逐字节一致。
- **M2 校验与槽位来源**：`paramsAs<T>` 类型不符返回空；槽位并存被读入拒绝（抛错）、写入前断言；合成拆成 base + 覆盖，三种形态共用一段代码；`hasInPlace()` 不再是死 API。验收：`MaterialDocumentTest` 13/13、材质与导入 20/20、场景/预制体相关 31/31。
- **公开头目录改名**：`Engine/Source` 的 38 个 `_include/` 与 `Generated/_include` 改为 `0_include/`（Git Graph/SCM 按 ASCII 路径排序，`_` 会排在 `C`/`S` 之后，`0_` 才能置顶；此前 `_include` 方案在 diff graph 不成立），插件与 ThirdParty 不动；`#include "Module/..."` 字符串零改动，改的是 include 根。同步 38 个模块 xmake、门禁 `PUBLIC_HEADER` 正则、`ya_history_replay*` 夹具、`header_deps` 示例与 code-index/render-arch 文档。验收：三目标全量构建、13/13、20/20、4/4、docs-index、真实运行 exit=0。
- **M3 生成侧去重（补齐）**：共享 `.slang` 声明的结构/枚举只由声明文件生成一份 C++ 定义，消费方只 include + `using` 别名；`ForwardViewLitPasses.h` 不再手写 9 条 offset static_assert。
- **M3 材质参数（PBR）**：`DeferredRender/PBRParams.slang` 是唯一声明，生成器按声明文件归属只产出一份 `PBRParamsData`；消费方头只 `#include` 并 `using`，不再重复定义。参数写入走 `ParamUBO` 的 `YA_REFLECT` 属性列表（ClassRegistry 是唯一字段来源），`alphaMode` 名字→值由 EnumRegistry 处理，未知名字失败；纹理槽仍走绑定。验收：13/13、20/20、`PBRMaterialParamsTest`、真实运行 exit=0。
- **生成目录整理**：`Generated/` 拆成 `include/`（人读的头）与 `meta/`（reflection JSON 与 stamp）；meta 改用点号 stem；`.spv` 不再产出（生成器只为拿反射而编译，运行时由 Slang 现编）。`Engine/Source` 的 include 字样零改动，只改 include 根。验收：三个目标构建、13/13、20/20、touch 后仍增量、树内 0 个 `.spv`。

## 重设计：材质单一真相

方案见 [render.md](../../architect/domains/render.md) 的 RENDER-EXT-01 / AUTH-02 / AUTH-03 / AUTH-04 / INV-01；结构见 [material-system.drawio](../../architect/material-system.drawio) 第二个 tab。

目标：参数只在 Slang 源声明一次，生成链产出结构、反射、参数表与注册；运行时只有 `MaterialType` 与 `MaterialInstance`（UBO 字节 + 槽绑定）；文档只存 `family` 与 `name→value`。

- **M1 生成链**：`slang_gen_header.py` 输出参数表、`YA_REFLECT` 块与注册代码，删除 `PBRMaterial.h` 末尾的手写外部反射。验收：生成表与现有结构字段一一对应。
- **M2 校验与槽位来源**：`FInPlaceMaterial` 按参数表校验，`paramsAs<T>` 类型一致才返回；`FMaterialSlot` 来源二选一（`asset` 或 `inPlace`），并存时序列化直接报错，运行时归一成"base + 覆盖"一条构造路径。JSON 保持扁平，不需要 `scalars` 子对象。验收：错误族读取返回空、并存槽位被拒，`MaterialDocument` 测试通过。
- **M3 按表写入**（本轮只做 PBR；Phong/Unlit 的 UBO 是两个手写结构、且 `GBufferPass_Phong` 与 `PhongLit` 的参数顺序不同，必须先在 M6 统一声明再换生成 UBO，不能对着手写结构按偏移写）：`PBRMaterial::applyFamilyParams` 的标量/向量改按生成表写入；`ETextureSlot`、`TextureParams`、`PBRParamsData` 收敛到一份共享 Slang 声明，`PBRForward.slang` 不再重复声明，forward 侧 12 行逐字段拷贝删除。三条口径：① 参数表只收可偏移写入的标量/向量/矩阵，数组与结构体不进；② 着色器声明的枚举（如 `EAlphaMode`）由生成器输出 `enum class` 与名字↔值表，文档存名字、运行时查表转换，C++ 不再手写 `== "MASK" ? 1 : ...`，未知名字按校验错误拒绝而不是落成 0；③ `textures[]` 属槽绑定而非参数，权威是着色器的 `ETextureSlot`，C++ 的 `EResource` 镜像删除，文档按槽名引用。验收：材质缓存 3 例 + 导入 17 例全绿。
- **M4 分桶**：`MaterialType` 携带 bucket，删除 `RenderFrameExtractor` 三处字符串分支。2026-11-18 已完成：`Material` 暴露 `MaterialType{name,bucket}`，PBR/Phong/Unlit 各自声明 bucket，提取器改走 `drawItemsFor` 枚举分派；新增 `BuiltinFamiliesCarryTheirBucket`，HelloMaterial 编辑器 61.3 FPS（Frame 1529）仍渲染三种族。
- **M5 单一变更检测**：缓存改为 type id + 字节比较，删除 `asset:<uuid>:<params>` 空间。当前已先加一层源键（asset handle/generation + in-place revision + 纹理解析状态）跳过未变材质的重复合成；键的 JSON 拼接仍待删除。2026-11-18 已完成缓存职责回归：`AssetRef` resolver 删除 `_slotCache/_pathCache`，只保留 AssetId↔path；非 document 引用改走 `AssetTypeDesc::runtimeSource`；`AssetManager` 在 decode/hash 前按 `(uuid, settingsHash, colorSpace)` 命中 `AssetTextureManager`；纹理条目按 `sourcePath` 建索引，path 版 invalidate/unload/reload 能到达 UUID 条目。
- **M6 清理**：删除三个手写 FamilyParams；Phong 补 `.slang` 或明确标 legacy；删除旧 `MaterialData` / `ImportedModelData`。
- **M6a MaterialFamilies 单一真相（提前到 M3 后）**：`FPBRFamilyParams`/`FPhongFamilyParams`/`FUnlitFamilyParams` 改为由 `[YaMaterialParams]` 同一份 Slang 声明生成（标量字段 + 由 `ETextureSlot` 派生的 `TextureSlot` 槽字段）；家族名/参数类型/工厂 creator 合并为一张注册表，删掉 `MaterialFamilies.cpp` 与 `MaterialRegistration.cpp` 的两套 `"pbr"/"phong"/"unlit"` 列表。验收：`MaterialFamilies.h` 手写结构删除，文档/导入/编辑器仍能解析，`ya asset check` 不依赖 Render3D。

顺序：M1 → M2 → M3 → M4 → M6a → M5 → M6 其余。M4 与 M6a 独立，先落 M4；M6a 的生成器 family schema 需要单独设计，不阻塞分桶。

## 正在做

- M6a：先扩展生成器 family schema，再让 `MaterialFamilies.h` 的三个手写结构消失；M4 的 `MaterialType` 已提供 bucket 分派。
- 编辑器热路径修复：`MaterialRuntimeCache` 按材质源键跳过未变材质的 `composeMaterialEffectiveParams`；`AssetRef` 不再持有缓存，纹理由 `AssetManager` 的 UUID 缓存承接。验收：HelloMaterial 编辑器 debug 56.4 FPS（Frame 1751）；MaterialRuntimeCache/MaterialDocument/PBR/导入 44 例 + 新增纹理缓存 2 例通过。

## 下一步

1. M4（分桶）已完成；下一步 **M6a（MaterialFamilies 单一真相）**，先扩展生成器的 family schema（标量字段 + 由 `ETextureSlot` 派生槽字段 + 默认值），再合并 family 参数/creator 注册表。
2. 归类三套既有失败，不改生产类型换测试绿：`EditorPropertyGraphTest`、`TextureAssetSlotTest`、`TerrainResolveEventTest`。
3. **7.5A** 确定性检查：死 shader 绑定、Constructor DSL、手写文档注册、裸 typedef 与函数指针、模块依赖。
4. **P8** 编辑器内容闭环，**P9** Vulkan 平台矩阵并合入 main。
5. ~~include 目录改名~~（已完成，见"公开头目录改名"）。

## 待裁决

- 上述五条 render 条款当前是"提议"；集中裁决时批准后转"目标"。
- M6 的 Phong：补一份 `.slang`（推荐），还是标 legacy 不进入新链路。

## 边界

- 实施在 `/Users/mark/1/craft/ya-wt-assets`，构建只走 `./ya`。
- 当前后端只验收 Vulkan。

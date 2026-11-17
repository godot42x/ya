# 当前状态

更新：2026-11-17（分支 `agent/assets`，HEAD `67d7c643`）。

## 已完成

- **P1–P6**：已交并 verified。证据见同目录 checkpoints。
- **P7 迁移与旧链删除**：`ff8418f3e` 删除运行时 Assimp 与旧模型链。
- **P7 审查闭环**：`8b34e85c` 按真实 family 导入，FBX 坐标系读场景元数据。
- **材质职责**：`67d7c643` 创建归 `MaterialFactory::createFamilyMaterial`，写参数归 `Material::applyFamilyParams`，`FMaterialFamilyEncoderRegistry` 整张删除；Assimp 导入器按阶段拆函数。
- **M1 生成链**：`[YaMaterialParams]` 标记 + `slang_gen_header.py` 产出 `<stem>.material.h`（`ya::material_types::kParamsOf<T>` 参数表 + 外部反射），`PBRMaterial.h` 手写反射删除。验收：20/20、两次生成逐字节一致。
- **M2 校验与槽位来源**：`paramsAs<T>` 类型不符返回空；槽位并存被读入拒绝（抛错）、写入前断言；合成拆成 base + 覆盖，三种形态共用一段代码；`hasInPlace()` 不再是死 API。验收：`MaterialDocumentTest` 13/13、材质与导入 20/20、场景/预制体相关 31/31。

## 重设计：材质单一真相

方案见 [render.md](../../architect/domains/render.md) 的 RENDER-EXT-01 / AUTH-02 / AUTH-03 / AUTH-04 / INV-01；结构见 [material-system.drawio](../../architect/material-system.drawio) 第二个 tab。

目标：参数只在 Slang 源声明一次，生成链产出结构、反射、参数表与注册；运行时只有 `MaterialType` 与 `MaterialInstance`（UBO 字节 + 槽绑定）；文档只存 `family` 与 `name→value`。

- **M1 生成链**：`slang_gen_header.py` 输出参数表、`YA_REFLECT` 块与注册代码，删除 `PBRMaterial.h` 末尾的手写外部反射。验收：生成表与现有结构字段一一对应。
- **M2 校验与槽位来源**：`FInPlaceMaterial` 按参数表校验，`paramsAs<T>` 类型一致才返回；`FMaterialSlot` 来源二选一（`asset` 或 `inPlace`），并存时序列化直接报错，运行时归一成"base + 覆盖"一条构造路径。JSON 保持扁平，不需要 `scalars` 子对象。验收：错误族读取返回空、并存槽位被拒，`MaterialDocument` 测试通过。
- **M3 按表写入**：`applyFamilyParams` 改为按偏移写入，删除三个逐字段实现；PBR 参数不再在 `PBRForward.slang` 重复声明，forward 侧逐字段拷贝随之删除。验收：材质缓存 3 例 + 导入 17 例全绿。
- **M4 分桶**：`MaterialType` 携带 bucket，删除 `RenderFrameExtractor` 三处字符串分支。验收：三种 family 的物体仍进各自 pass。
- **M5 单一变更检测**：缓存改为 type id + 字节比较，删除 `asset:<uuid>:<params>` 空间。
- **M6 清理**：删除三个手写 FamilyParams；Phong 补 `.slang` 或明确标 legacy；删除旧 `MaterialData` / `ImportedModelData`。

顺序：M1 → M2 → M3 → M4 → M5 → M6。M1、M2 不动运行时，可先落。

## 正在做

- 生成目录整理（下面第 5 条），之后接 M3 按表写入。

## 下一步

1. 生成目录整理：`Generated/` 拆成 `include/`（人类可读的 C++ 头）与 `meta/`（reflection JSON 与 stamp）；不再产出 `.spv`——生成器只为拿反射而编译，运行时由 Slang 现编，现有 31 个 `.spv` 是丢弃物。头保持点号扁平名（`DeferredRender.GBufferPass_PBR.slang.h`），不按源码层级镜像：镜像会让 `Common.Limits.slang.h` 在 RHI 与其他模块出现两种写法，或失去 RHI 只暴露 `Generated/Common` 的 include 隔离。`meta/` 改用同一套 dotted stem——现在用裸 basename，两个子目录同名 shader 会互相覆盖。同步 `Shader.xmake.lua`、`proof.py`、`ignored_source_lint`、`bundle` 与两个生成器测试。
2. M3（按表写入）→ M4（分桶）→ M5（单一变更检测）→ M6（清理）。
3. 归类三套既有失败，不改生产类型换测试绿：`EditorPropertyGraphTest`、`TextureAssetSlotTest`、`TerrainResolveEventTest`。
4. **7.5A** 确定性检查：死 shader 绑定、Constructor DSL、手写文档注册、裸 typedef 与函数指针、模块依赖。
5. **P8** 编辑器内容闭环，**P9** Vulkan 平台矩阵并合入 main。

## 待裁决

- 上述五条 render 条款当前是"提议"；集中裁决时批准后转"目标"。
- M6 的 Phong：补一份 `.slang`（推荐），还是标 legacy 不进入新链路。

## 边界

- 实施在 `/Users/mark/1/craft/ya-wt-assets`，构建只走 `./ya`。
- 当前后端只验收 Vulkan。

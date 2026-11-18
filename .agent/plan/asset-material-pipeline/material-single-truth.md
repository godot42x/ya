# 材质单一真相（M 系列）

状态：2026-11-18。M1–M4 已验证，M6a 进行，M5/M6 未开始。架构规则见 [契约](contracts.md) §4.3 与 [render.md](../../architect/domains/render.md) 的 RENDER-EXT-01 / AUTH-02 / AUTH-03 / AUTH-04 / INV-01。

## 目标

参数只在 Slang 源声明一次；生成链产出 C++ 结构、反射、参数表与注册；运行时只有 `MaterialType` 与 `MaterialInstance`（UBO 字节 + 槽绑定）。文档只存 `family` 与 `name->value`，禁止手写 UBO、FamilyParams 或平行字段表。

## 任务

| ID | 状态 | 内容 | 验收 |
| --- | --- | --- | --- |
| M1 | verified | `[YaMaterialParams]` + `slang_gen_header.py` 生成参数表与反射；删除 `PBRMaterial.h` 手写反射 | 生成表与结构字段一致；两次生成逐字节一致 |
| M2 | verified | `paramsAs<T>` 类型校验；槽位 asset/inPlace 并存拒绝；合成统一走 base + 覆盖 | `MaterialDocumentTest` 13/13；材质/导入 20/20；场景/预制体 31/31 |
| M3 | verified | PBR 共享 Slang 声明；按反射表写参数；枚举名走 EnumRegistry；纹理槽按槽名引用 | 13/13；20/20；真实运行 exit 0 |
| M4 | verified | `MaterialType{name,bucket}`；PBR/Phong/Unlit 自带 bucket；提取器按枚举分桶 | `BuiltinFamiliesCarryTheirBucket`；HelloMaterial 61.3 FPS，三族正常绘制 |
| M6a | active | 三族声明一次替换（先收敛 Phong/Unlit UBO），生成 authoring params 与 family 注册表，删除手写 `MaterialFamilies` 结构 | 文档/导入/编辑器仍能解析；`ya asset check` 不依赖 Render3D；不保留 PBR-only 或 legacy 分支 |
| M5 | planned | 材质缓存改 type id + 字节比较，删除 `asset:<uuid>:<params>` 空间与 JSON 拼接源键 | 未变材质不重复合成；命中/失效/共享材质用例 |
| M6 | planned | 删三个手写 FamilyParams、Phong/Unlit 手写 UBO、旧 `MaterialData` / `ImportedModelData` | 旧链 grep 清零；构建与真实运行通过 |

顺序：M1 -> M2 -> M3 -> M4 -> M6a -> M5 -> M6。M6a 是纯声明/生成/注册工作，颜色空间不进入 M6a。

## M6a 边界

- 族名、参数类型、factory creator 只留一张注册表；不再保留 `MaterialFamilies.cpp` 与 `MaterialRegistration.cpp` 两套字符串列表。
- 生成参数包含标量字段、默认值，以及由 `ETextureSlot` 派生的槽字段。
- 导入默认值、编辑器预设/地形、`RenderCompanionSpecs`、`AppAutomationControlService` 中仍硬编码的 `"pbr"/"phong"/"unlit"` 必须一并迁走，否则 M6a 只清掉一半。
- 验收还必须包含 `./ya package HelloMaterial --smoke-run` 与五根 `ya asset check`，避免只在开发态成立。

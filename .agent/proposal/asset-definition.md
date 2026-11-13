# 资产定义（asset definition）：哪些事实必须静态声明

Status: **活跃**（CP1 已落：后缀与打包策略已合成一处，见 `../plan/archive/asset-pipeline/progress.md`；依赖生产者与属性键仍分散）（缺陷与判据已确认，接口形状未定；本文件不写实现方案）

2026-11-07。起因：用户问「是不是应该有一个 asset 定义？我们不用 uasset，但一个资产有哪些字段必须静态确定，
而不是 JSON + 代码里硬编码（用反射）」。

## 现状：一份定义被拆成五处平行表

同一个事实（"这是什么资产、怎么读它"）今天写在五个地方，任一处漏改就产生一类缺陷：

| 事实 | 写在哪 | 已经出过的问题 |
| --- | --- | --- |
| 后缀 → 资产类型 | `AssetTypeDesc.extensions`（`Core/Common/AssetRef.cpp`） | `Mesh` 与 `Model` 声明同一批后缀，类型表无法表达"mesh 是 Model 的子项" |
| 后缀 → 依赖生产者 | `AssetDependencyScanner::scanAssetFile` 的 dispatch | 每加一种文档就要在扫描器里补一条分支，漏了就"闭包里少边" |
| 后缀 → 能否进包 | `Script/ya_tools/package/bundle.py` 的 `_UNREADABLE_MODEL_SUFFIXES` / `_GLTF_NEEDING_CONVERSION_SUFFIXES` | `.glb` 既是源又是 cook 产物，按后缀判把 cook 产物拒了（P0 已修） |
| 文档类型 → 反射类 | `Core/Common/DocumentClasses`（typeId → 类名） | `.yaui` 的 `fields._assetPath` 曾是"另一个模块里的按名读取"（已删） |
| 加载期属性键 | `AssetMeta.properties` + 代码里的字符串键（`AssetTextureImport.cpp` 的 `meta.getString("colorSpace")` 等 6 处） | 键没有编译期归属：拼错不报错，改字段名不会带动读取方 |

共同点：**这些事实都是"代码在还没读懂 JSON 之前就要用"的**，所以它们必须在编译期确定；但今天它们各自手写成表，
而不是从一个定义里派生。

## 判据：哪些必须静态，哪些该留在文档里

分界线不是"静态 vs JSON"，而是**谁拥有解释权**：

| 类别 | 必须静态？ | 理由 |
| --- | --- | --- |
| 身份：typeId、后缀、是否文档 | **是** | 在任何字段被读之前就要用；注册表、打包器、编辑器都靠它 |
| 版本 + schema | **是** | 未知版本必须拒绝；未知字段的处理策略（拒绝/忽略）要按类型声明，不能全局猜 |
| 依赖生产者（用哪个反射根产边） | **是** | 打包与"谁在用"都依赖它；否则又退回后缀白名单 |
| 缓存身份（路径 + 设置 hash） | **是** | 决定 "同一路径加载两次是否同一份"；猜错会得到陈旧资源 |
| 派生策略：能否进包、能否被场景引用 | **是** | 这条就是 P0 的 `Content/` vs `Derived/` 规则 |
| 引用语义：哪些字段是资产引用 | **是**（已实现） | `.assetReference()` + 反射；应为唯一来源 |
| 编辑器元数据：displayName/category/icon | 是（弱） | UI 要读，但没有它也不影响运行 |
| 内容/载荷：每个实例的数据 | **否** | 反射结构 + 通用 JSON 序列化已经覆盖，手写只会漂移 |
| 第三方导入器私有 KV | **否，但键要声明** | 允许透传，但不允许代码用 `getString("键名")` 试探；键应来自声明 |

## 已经具备的零件（不需要新机制）

- 反射：`YA_REFLECT_BEGIN/FIELD` + `MetaBuilder`（`.assetReference()` 已在用），`SceneSerializer` 已能通用读写；
- 类型注册：`AssetTypeRegistry`（现在只有 identity + UI 字段）；
- 文档类型映射：`Core/Common/DocumentClasses`（typeId → 反射类）；
- 扫描器：已能按"文档根反射类"产边（`.yatileset.json` / `.yaanim.json` 走的都是这条路）。

## 缺的是"一个定义"本身（未定）

现在没有任何一处能回答"这类资产共有的、机器可读的契约"，于是每个消费者各自维护一份子集。
真正缺的是：**把上表"必须静态"的那几项收进同一处声明，让注册表 / 扫描器 / 打包器 / 编辑器都读它**。

形状未定，且不要重新发明容器：`../plan/archive/asset-pipeline/plan.md` 的边界仍然有效——不做自定义二进制容器，
资产本体仍是文本（反射 JSON），静态声明只描述"怎么读、能不能引用、要不要重建"。

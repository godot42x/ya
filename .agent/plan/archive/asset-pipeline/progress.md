# 资源管线 · 进度

2026-10-25 起记录。计划（目标、阶段、边界）见 [plan.md](plan.md)，这里只记执行结果与证据。

## 当前摘要：2026-11-09 完整计划

- 当前交付为用户单独要求的计划文件；[plan](./plan.md) 是执行入口，C0–C8 的28项实现能力均为 not_started，状态以[矩阵](./feature_matrix.json)为准。
- 已完成源码/内容调用面盘点、14项缺口、14个迁移面、数据归属/格式/重导入/事务契约、9个checkpoint、16组验收场景，以及跨session恢复步骤。
- [迁移清单](./migration-inventory.md)包含运行时模型展开、外部动画、editor/自动化、示例和测试的旧→新及删除条件，不只替换一个组件头。
- CP1仍为部分完成：fallback、producer双表、两个editor旧成员读点未修；此前策略探测因ya-deps SIGABRT进入fallback，不能算定义导出链路通过。
- 本轮未改引擎代码、未构建引擎、未验收独立包；历史AP绿项不自动使新矩阵通过。文档验证结果见本轮记录。
- 下一实现入口为[C0定义消费](./checkpoints-foundation.md)：先重新核对基线/注册集合及工具失败，再一次迁完消费者；执行整线仍需用户明确指令。

## 2026-11-09 — 计划细化（仅文档）

审计基线0b384e59a；保留文本/反射、源旁sidecar、可编辑模型文档、GLB载荷和逻辑引用的已定结论。
plan重写为唯一执行索引；方向文件链接至执行计划；新增inventory、contracts、三份checkpoint细节、validation和能力矩阵。
最小独立包验收提前放入C4；C7再收口全类型/profile，C8补真实平台/后端证据和耦合删除。
尚未运行的实现验收全部留空证据；计划本身完成不计入实现进度。
文档验证：仓库lint通过（10项既存体量债务）；本线相对链接/文件预算、JSON、D/M/V覆盖、能力关联和checkpoint依赖无环检查通过。
同时修复本页历史defects链接并保留其当时语境；没有运行本线计划中的任何引擎/产品验收。

## 2026-11-06 — AP-02（第一半）：cook + lock + verify

载荷格式决定落盘在 plan.md：**派生产物 = glTF 2.0 单文件 GLB**（边界只禁止"自定义二进制容器"，交换格式不算容器）。

实现（`ya-asset` 工具，host-only，链接 Assimp）：

- `cook <source> --project-root <dir>`：导入 → 导出 GLB → `Derived/<stem>.<hash>.glb` → 合并 `Assets.lock.json`；
- `verify --project-root <dir>`：逐条重算 source/output hash，不一致就点名 + exit 1；
- `./ya asset cook|verify` 也打通了（`Script/ya_cli/commands.py` 的 asset 子命令扩展）。

实测（characterMedium.fbx）：

| 检查 | 结果 |
| --- | --- |
| cook | `Derived/characterMedium.385184c9ef5273c7.glb`（128 KB）+ lock 里 sourceHash `421b4f4aa5560327` |
| verify（干净） | `lock verified: 1 entry match the disk`，exit 0 |
| 改坏派生文件 | `expected 385184c9ef5273c7, on disk b4e04c8cd2f52d4d` + `1 entry is stale`，**exit 1** |
| 重新 cook | **同一个 hash** 385184c9ef5273c7 → 可重现 |

未做：运行时读 GLB（Fragment 引用内容寻址 mesh）、`verify` 接进 `./ya ci`。

## 2026-11-06 — AP-02（第二半）：verify 进 ci

`./ya ci` 增加 `_ci_asset_lock()` 门禁：项目根有 `Assets.lock.json` 才跑，没有就打印一行跳过。

两条实测：

| 场景 | 结果 |
| --- | --- |
| 没有 lock | `[ci] asset lock: none (no cooked assets in this tree)` |
| 有 lock 但派生文件对不上 | **exit 1** + `asset lock does not match the disk: Derived/ is stale, re-cook the sources` |

### 同时确认的下一步（重要）

运行时读 GLB **不需要新写读取器**：仓库里已经有 `Resource/Import/Model/GltfImporter.cpp`（1018 行，纯 tinygltf，
产出 `ImportedModelData`）。它今天只在 `ya-resource-import`（编辑器专用）里编译，所以发行版没有它。
下一步是把 glTF 那条从该模块里拆成运行时也能链接的目标（`ya-resource-gltf`），在 `AppLifecycle` 里无条件安装——
这才是"打包后不引用源文件也能显示模型"的路，而不是发明第六个读取器。

## 2026-11-06 — 运行时读 GLB：把 glTF 从编辑器模块里拆出来

事实澄清（比"写一个新读取器"重要）：仓库里**早就有** `GltfImporter.cpp`（1018 行，纯 tinygltf，产出 `ImportedModelData`），
它只是编在 `ya-resource-import` 里，而那个目标被定义为"编辑器专用，发行版不链接"——于是**包里的模型根本无法显示**。

这一轮把它拆成运行时可链接的目标：

- 新目标 `ya-resource-gltf`（`Gltf/GltfImporter.cpp` + `TinyGLTF.cpp`，只依赖 tinygltf，无 Assimp）；
- `ya-resource-import` 改为依赖它，自己只留 Assimp 与 dispatch；
- `GameRuntime` **无条件**依赖 `ya-resource-gltf`；
- `AppLifecycle` 先装 `installGltfModelImporter()`（生产：只认 glTF），编辑器再由 `installBuiltinModelImporters()` 覆盖成 glTF-first + Assimp；
- `ya-asset inspect --gltf-only` 用于在没有打包构建的情况下，直接验证"生产读取器"能读 cook 出来的文件。

验证：

| 检查 | 结果 |
| --- | --- |
| 生产读取器读 cook 产物 | `kind: model`、`meshes[0].name = characterMedium_0`、`warnings: []` |
| 同一文件走编辑器 dispatch | `vertexCount: 1029` |
| 全量 `ya-testing` 构建 | build ok（拆分后无重复符号、无 undefined symbol） |

## 2026-11-06 — 开发树验证：glTF 读取链路可用（**不是打包验收**）

端到端证据（桌面 Vulkan，`./ya run HelloMaterial -- --scene … --exit-after-frame=40`，exit 0）：

```
submitModelLoad: async decode 'Content/Models/Monkey.glb'
ImportedModelData::decode: 'Content/Models/Monkey.glb' via TinyGLTF -> 2 meshes, 3 materials, 0 skeletons, 0 clips
ImportedModelData::createModel: 'Content/Models/Monkey.glb' -> 2 GPU meshes, 0 skeletons
Async model ready: 'Content/Models/Monkey.glb' (2 meshes, 3 materials, 0 bones)
```

做法：`cook Engine/Content/Misc/Monkey.obj` → `Derived/Monkey.b78bfdf281f30515.glb`，场景里**只引用**
`Content:Models/Monkey.glb`（源 `.obj` 一次都没被读，日志里没有 Assimp 的 .obj 加载）。

**更正（同日）**：本条最初写作"验收达成"，是错的。它跑的是**开发树**里的 `--scene`，读的 `Content:Models/Monkey.glb`
是一个**源**资产；既没有打包，也没有证明"源文件不在包里"。AP-02 的正确状态是"cook / verify / ci 有，**包内验收未做**"。
当时的阻断项与其余缺陷记录见[导入形状缺陷](../../proposal/asset-import-shape.md)；当时打包器把 .glb/.gltf 判为不可读源模型，当前状态以[迁移清单](./migration-inventory.md)和本页摘要为准。

两个踩坑（都值得记住）：

1. 项目内资产要用 **`Content:` 挂载前缀**，不是仓库相对路径。用 `Example/HelloMaterial/Content/Models/Monkey.glb` 时
   引擎报 `mount `Example` is not mounted`，然后 TinyGLTF 才会失败——错误最先出现在挂载层，不在读取器。
2. `--scene` 传绝对路径不会破坏挂载，但挂载表来自项目引导；先确认日志里没有 `is not mounted` 再判断读取器。

## 2026-11-07 — P0：引用层规则 + 打包判据（放行 cook 产物）

用户拍板：sidecar 放在 Content 源文件旁边；**立刻做 P0**。

改动（`Script/ya_bundle_tool.py`）：

| 规则 | 之前 | 现在 |
| --- | --- | --- |
| `.glb` | 与 `.obj` 同列，被判「本构建读不了」 | **可发**：自包含（JSON 块 + 一个 BIN 块），运行时链的就是 glTF 读取器 |
| `.gltf` / `.bin` | 同上 | 单独一条理由：按 URI 引用 buffer/image，图里没有生产者，裁剪后会缺文件 → 要求 cook 成 `.glb` |
| `.obj/.fbx/.dae/.stl/.ply/.mtl` | 混在一起 | 仍拒绝，理由不变（没有任何读取器） |
| `Derived/**` 出现在引用里 | 无检查 | **拒绝**：身份是源，缓存不进入引用层 |

验证：

- `Script/test_web_package.py` → **15 OK**（新增 3 条：`.glb` 放行、`.gltf` 单独理由、`Derived/` 引用被拒）；
- 真实闭包：HelloMaterial 仍被拒（`characterMedium.fbx` / `backpack.obj` / `Monkey.obj` — **按名可行动**）；
- 2DRpgPrototype **gate: pass**（90 资产）——没有回归。

## 2026-11-07 — 资产定义收敛（CP1）：后缀与打包策略合成一处

用户拍板「先做收敛」。原来同一事实散在四处，现在后缀 + 策略只剩一处声明：

| 之前 | 现在 |
| --- | --- |
| `AssetTypeDesc.extensions`（纯字符串）+ 打包器两个后缀常量 + `ya-deps` 自己的 `hasProducer` 白名单 | `AssetTypeDesc.suffixes`（每条 `{suffix, packing}`，`Shippable` / `NeedsConversion` / `Unreadable`）；`ya-deps --asset-types` 导出；打包器与 `ya-deps` 都读它 |
| 扫描器 dispatch 与 `ya-deps` 各自列"哪些格式有生产者" | 扫描器导出 `hasDependencyProducer()`；`ya-deps` 调用它；dispatch 尾部加漂移守卫（列了却没分支 → 具名诊断） |

验证：

- `ya-deps --asset-types` 真机输出：`.glb` → shippable、`.gltf`/`.bin` → needs_conversion、`.obj/.mtl/.fbx/.dae/.stl/.ply` → unreadable；
- 打包器 `_packing_policy()` 打印的正是注册表那两组（不再是脚本里的副本；工具缺失时回退并**打印警告**）；
- `Script/test_web_package.py` **15 OK**；真实闭包：HelloMaterial 仍按名拒绝、2DRpgPrototype pass（90 资产）。

未收敛的两项（提案里记着）：按类型的依赖生产者（现在靠扫描器 dispatch 的后缀分支）、`AssetMeta` 的字符串键。

# 当前状态

更新：2026-11-17（分支 `agent/assets`，P1–P6 已交，P6 verified；P7 旧链已删除并迁移，见下）。

## 已完成

- **P1 / P1.5 / P1.6 / P1.8**：128 位 `AssetId`、原子文件读写、sidecar 与外部挂载、VFS 挂载表、`{uuid, hint}` 引用、声明式依赖扫描与 `AssetIndex`、`AssetOperations where/check/mv/rm`；Lua 裸名搜索。证据见 [checkpoints/P1.md](checkpoints/P1.md)。
- **P2 包清单与按 UUID 闭包**：`ya-asset deps/types`、严格 manifest、SHA-256 内容寻址、包运行时只读清单。证据见 [checkpoints/P2.md](checkpoints/P2.md)。
- **P3 / P3.5 导入框架与 Derived**：`DerivedCache` 固定根 + generation + ProcessLock；纹理 `image-v1`；命令并入 `ya-asset`。证据见 [checkpoints/P3.md](checkpoints/P3.md)、[P3.5](checkpoints/P3.5.md)。
- **P4 材质与 MeshRenderer**：扁平材质文档、就地参数、family 注册、`MaterialRuntimeCache`、编辑器材质段。证据见 [checkpoints/P4.md](checkpoints/P4.md)。
- **P5 预制体与实例**（verified）：prefab 文档、实例展开/覆盖、热更新 generation、依赖扫描与编辑器覆盖列表。证据见 [checkpoints/P5.md](checkpoints/P5.md)。
- **P6 glTF 导入**（verified）：`glb-v1/material-v1/prefab-v1`、7 槽 PBR、Animator 采样、蒙皮四实例真机渲染、Frame 5/35 像素判据、最小包 `--smoke-run` exit 0。证据见 [checkpoints/P6.md](checkpoints/P6.md)。
- **P7 迁移模型场景并删除旧链**（未 verified）：`CompanionInstanceComponent` 取代 `ManagedChildComponent`；11 族旧代码与运行时 Assimp 依赖物理删除；`Monkey.obj` → phong、`backpack.obj` → pbr、背包 5 张纹理补 sidecar；派生材质产物后缀统一 `.ya.material.json`；`HelloMaterial` / `Sponza` 场景改成预制体实例与就地材质槽，`generate_perflab.py` 同步产出；相机构体改 `MeshRendererComponent` + 外部 sidecar `Engine/Content/Editor/Gizmos/camera_body.obj.ya-meta.json`。五个 target 编译通过、`otool` 无 assimp/`ya-resource-import`、旧链 grep 为 0、五个 `asset check` 无 error、`./ya package … --smoke-run` exit 0。

## P7 未闭环（需决策）

- 测试套件在该 worktree 上多处红/崩，且与本次删除无关：`EditorPropertyGraphTest` 两条 validation 用例因跨模块 `std::any` 取 `ManipulateSpec` 抛 `bad any cast`；`TextureAssetSlotTest`/`TerrainResolveEventTest` 仍按“路径即身份”断言；`WidgetLayoutTest.UnifiedLayoutSpecMapsBoxCrossAlignStartAndEnd` 直接 SIGTRAP。全量 `ya-testing` 会因此中断，不能用“全绿”表述。
- 打包侧补了两处：`Assets/manifest.json` 现在列出 engine-provided 的 builtin mesh id，引用审计不再把内置图元当缺失；`Content` 里按 `Engine://ThirdParty/...` 命名的 skybox/HDR 现在进 closure。这两处由本次迁移（内置 id 进场景、`AssetClosure.scene.json` 的 skybox 引用）暴露，改的是打包工具而不是绕过审计。

## 下一步顺序

1. **P7 迁移模型场景并删除旧链**：Obj/旧模型导入与 `StaticMeshComponent` 兼容路径退出。
2. **P8 编辑器闭环 → P9 平台矩阵与合入 main**。

## 边界与限制

- 实施在独立 worktree `/Users/mark/1/craft/ya-wt-assets`，构建只走 `./ya` / `Script/agent/ya_build.py`。
- 当前构建后端仅 Vulkan；GL / WebGL2 在 `oldmain` 有历史实现，本线不阻塞于双后端。

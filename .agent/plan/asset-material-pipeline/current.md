# 当前状态

更新：2026-11-17（分支 `agent/assets`，P1–P6 已交，P6 verified）。

## 已完成

- **P1 / P1.5 / P1.6 / P1.8**：128 位 `AssetId`、原子文件读写、sidecar 与外部挂载、VFS 挂载表、`{uuid, hint}` 引用、声明式依赖扫描与 `AssetIndex`、`AssetOperations where/check/mv/rm`；Lua 裸名搜索。证据见 [checkpoints/P1.md](checkpoints/P1.md)。
- **P2 包清单与按 UUID 闭包**：`ya-asset deps/types`、严格 manifest、SHA-256 内容寻址、包运行时只读清单。证据见 [checkpoints/P2.md](checkpoints/P2.md)。
- **P3 / P3.5 导入框架与 Derived**：`DerivedCache` 固定根 + generation + ProcessLock；纹理 `image-v1`；命令并入 `ya-asset`。证据见 [checkpoints/P3.md](checkpoints/P3.md)、[P3.5](checkpoints/P3.5.md)。
- **P4 材质与 MeshRenderer**：扁平材质文档、就地参数、family 注册、`MaterialRuntimeCache`、编辑器材质段。证据见 [checkpoints/P4.md](checkpoints/P4.md)。
- **P5 预制体与实例**（verified）：prefab 文档、实例展开/覆盖、热更新 generation、依赖扫描与编辑器覆盖列表。证据见 [checkpoints/P5.md](checkpoints/P5.md)。
- **P6 glTF 导入**（verified）：`glb-v1/material-v1/prefab-v1`、7 槽 PBR、Animator 采样、蒙皮四实例真机渲染、Frame 5/35 像素判据、最小包 `--smoke-run` exit 0。证据见 [checkpoints/P6.md](checkpoints/P6.md)。

## 下一步顺序

1. **P7 迁移模型场景并删除旧链**：Obj/旧模型导入与 `StaticMeshComponent` 兼容路径退出。
2. **P8 编辑器闭环 → P9 平台矩阵与合入 main**。

## 边界与限制

- 实施在独立 worktree `/Users/mark/1/craft/ya-wt-assets`，构建只走 `./ya` / `Script/agent/ya_build.py`。
- 当前构建后端仅 Vulkan；GL / WebGL2 在 `oldmain` 有历史实现，本线不阻塞于双后端。

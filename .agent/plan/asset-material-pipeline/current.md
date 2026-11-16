# 当前状态

更新：2026-11-16（分支 `agent/assets`）。

## 已完成

- **P1 第 1–4 步**：128 位 `AssetId`、原子文件读写、owner-schema `AssetMeta`、`AssetRegistry` 扫描诊断；VFS 挂载表（`Project://` / `ProjectContent://` / `Engine://`）；引用切到 `{uuid, hint}`；声明式依赖扫描与 `AssetIndex`（2DRpg 123 唯一边 / 201 声明，五根 `0 error / 0 warning`）；只读命令 `./ya asset where | check`。
- **P1.5 扩展点**：`AssetRef` 自述 `assetTypeDesc()`，`ClassRegistry` 自动收集，`IAssetRefResolver::acquire(type_index_t, AssetId)`。
- **P1.6 路径与 Lua 搜索**：`FPath` / `FPaths` 隐藏挂载拼写；Lua 经宿主追加 `package.path` 裸名 `require`；Lua 脚本资产化延后（[D8](decisions/D8-lua-script-assets-deferred.md)）。

## 下一步顺序

1. **P1 第 5 步写路径**：`AssetOperations` 实现 `mv` / `rm` + [D3](decisions/D3-command-host-and-write-authority.md) 活实例探活与写锁，完成端到端移动跟随与引用拒删验收。
2. **P1.8 外部挂载元数据**：按 [D9](decisions/D9-external-meta-and-engine-content.md) 实现 `<projectRoot>/.ya-meta/<Mount>/<rel>.ya-meta.json` 扫描、生成与 `overrides`/`basedOn`。
3. **P2 → P3 → P4 → P5 → P6 → P7/P8 → P9**：按 UUID 闭包打包 → `Derived` 导入与纹理产物 → 材质与 `MeshRenderer` → 预制体与实例 → glTF 导入 → 迁模型删旧链 / 编辑器闭环 → Vulkan 平台验收合入。

## 边界与限制

- 实施在独立 worktree `/Users/mark/1/craft/ya-wt-assets`，构建只走 `./ya` / `Script/agent/ya_build.py`。
- 当前构建后端仅 Vulkan；GL / WebGL2 在 `oldmain` 有历史全量实现，本线不阻塞于双后端，后续单开专项批判性 pick。
- `ReflectionAssetFieldAuditTest` 归反射审计支线，不在 P1 阻塞范围。

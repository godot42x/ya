# 当前状态

更新：2026-11-17（分支 `agent/assets`，P1–P4 已完成，P5 Stage 1/2 已交）。

## 已完成

- **P1 第 1–5 步**：128 位 `AssetId`、原子文件读写、owner-schema `AssetMeta`、`AssetRegistry` 扫描诊断；VFS 挂载表（`Project://` / `ProjectContent://` / `Engine://`）；引用切到 `{uuid, hint}`；声明式依赖扫描与 `AssetIndex`（2DRpg 123 唯一边 / 201 声明，五根 `0 error / 0 warning`）；`AssetOperations` 的 `where` / `check` / `mv` / `rm` 与 [D3](decisions/D3-command-host-and-write-authority.md) 活实例写权威（`f9ec46ddc`）。
- **P1.5 扩展点**：`AssetRef` 自述 `assetTypeDesc()`，`ClassRegistry` 自动收集，`IAssetRefResolver::acquire(type_index_t, AssetId)`。
- **P1.6 路径与 Lua 搜索**：`FPath` / `FPaths` 隐藏挂载拼写；Lua 经宿主追加 `package.path` 裸名 `require`；Lua 脚本资产化延后（[D8](decisions/D8-lua-script-assets-deferred.md)）。
- **P1.8 外部挂载元数据**：`AssetRegistry::scanProject` 统一扫描内容根与 `<projectRoot>/.ya-meta/<Mount>/<rel>.ya-meta.json`；外部身份侧车、引擎共享资产 `overrides` + `basedOn` 合并与 `UpstreamChanged` 警告；`ensureSidecarFor`/工具写外部侧车只落项目树，`rm` 只解绑项目侧车；`AssetRecord` 带 `sidecarPath`/有效 `meta`。
- **P2 包清单与按 UUID 闭包**：新增 `ya-deps`（根集合=defaultScene + 项目场景 + Scripts/UI Lua；输出闭包资产的 uuid/kind/format/sourcePath/canonicalSpelling 与非资产路径）；manifest 严格解析与 `AssetRegistry::loadFromManifest`；资产按 SHA-256 内容寻址；包运行时不扫盘、包外路径拒绝；`AppBootstrap` 按可执行文件目录定位包根。证据见 [checkpoints/P2.md](checkpoints/P2.md)。
- **P3 导入框架、Derived 与纹理产物**：Core SHA-256、`DerivedCache`（固定 `Derived/`、`current.json` + generation manifest、规范 buildKey、原子发布、current+previous GC、`asset-import:<uuid>` ProcessLock）；`AssetImporterRegistry` 与 Texture `image-v1`；`./ya asset import [spelling|--all] [--force]`；开发运行时 UUID 纹理必须命中 current Derived，缺失/过期报错并提示导入，缺失纹理显示洋红棋盘；包清单纹理改为 `image-v1` 且打包前补 Derived。证据见 [checkpoints/P3.md](checkpoints/P3.md)。
- **P3.5 命令与路径收口**：`ya-deps` 删除并并入 `ya-asset deps/types`（`AssetOperations::dependencies` / `assetTypes`）；`DerivedCache::defaultRoot()` 取 Engine 挂载父目录；`FPath` 拒绝 Windows 非法段与尾随空格/点，`AssetRegistry`/`ensureSidecarFor`/`move` 同口径拒绝。证据见 [checkpoints/P3.5.md](checkpoints/P3.5.md)。
- **P4 材质与 MeshRenderer**：扁平 `.ya.material.json`（`type/version/uuid` + family 稀疏字段）、`FInPlaceMaterial` 强类型参数与 parent 合成、`FMaterialFamilyRegistry`/编码器分层；`MeshRendererComponent` 与 `MaterialRuntimeCache`（同 AssetId 共享一个 `Material*`、就地槽复用指针、共享文档 generation 就地更新、切换/销毁帧安全退休）；内建 Cube/Sphere/Plane/Quad 与编辑器 Cube/Sphere/Plane 预设、`EditorMeshRendererSection`、材质文档反射编辑与保存；`FMaterialSlot` 向量经反射往返（场景加载不再丢材质）。证据见 [checkpoints/P4.md](checkpoints/P4.md)。

- **P5 预制体与实例**：`.prefab.json` 文档/注册、场景实例条目、展开与重展开、显式覆盖、热更新 generation、依赖扫描；编辑器支持打开实例化、Inspector 覆盖列表/Revert、Save Subtree as Prefab。证据见 [checkpoints/P5.md](checkpoints/P5.md)。

## 下一步顺序

1. **P6 → P7/P8 → P9**：材质与 `MeshRenderer` → 预制体与实例 → glTF 导入 → 迁模型删旧链 / 编辑器闭环 → Vulkan 平台验收合入。

## 边界与限制

- 实施在独立 worktree `/Users/mark/1/craft/ya-wt-assets`，构建只走 `./ya` / `Script/agent/ya_build.py`。
- 当前构建后端仅 Vulkan；GL / WebGL2 在 `oldmain` 有历史全量实现，本线不阻塞于双后端，后续单开专项批判性 pick。
- `ReflectionAssetFieldAuditTest` 归反射审计支线，不在 P1 阻塞范围。
# 当前状态

更新：2026-11-18（分支 `agent/assets`）。当前阶段、下一步、阻塞与限制只记在这里；历史验收见 [checkpoints](checkpoints/)，材质重设计见 [material-single-truth.md](material-single-truth.md)。

## 当前阶段

- 材质 M1–M6 已完成并验证：三族 Slang 声明只写一次；生成 authoring params / 默认值 / 槽位 / family 名；单一 family 注册表；运行时缓存按 params 类型 + 字节比较，不再拼 JSON 源键；旧 `MaterialData` / `ImportedModelData` 已删除。
- 资产导入设置：`FTextureImportSettings` 仍由 `AssetMeta.settings` 派生，材质槽只挂 `TextureRef`；纹理 GPU 身份为 `(uuid, effectiveTextureSettingsHash)`，digest 含归一化默认值与 colorSpace。
- `ya asset settings` 的读取、稀疏侧车写入、`--apply` 重导入已通；external override 可写项目侧 `.ya-meta`，非法枚举值在 CLI 和 Inspector 都拒绝。
- Asset Inspector 已有反射绑定的导入设置表单、Apply & Reimport、外部 override 提示与 dirty 状态；P8 编辑器全链路和 P9 平台矩阵未完成。

## 下一步

1. **P8**：在真实编辑器里走 Content Browser → Asset Inspector → 改 colorSpace → Apply → 纹理重导入；补内容浏览器分组/隐藏 meta/错误标记、拖拽、材质 extract/relink/retired、prefab override/Revert、AssetOperations 的移动/改名/删除回归。
2. **P9**：Vulkan 平台矩阵；全部通过后用 CAS 替换 main。
3. 收尾全量验证：`./ya b ya-testing`、`ya-testing`、五根 `ya asset check`、`./ya package HelloMaterial --smoke-run`、真实编辑器启动。

## 阻塞与限制

- `AssetMeta::settingsHash()` 仍哈希侧车原始 JSON，只给非纹理解码器；纹理路径使用 effective digest，二者不要合并。
- 全量 `ya-testing` 目前仍有 11 个失败，集中在场景重存/PerfLab/Sprite/Editor 内容打开器及两个全量顺序相关用例；本次改动的定向套件（材质、缓存、导入设置、TextureAssetSlot、TerrainResolve）均通过。不要把全量红当成单条改动回归，也不要为压红改生产类型。
- 真实编辑器用 `--exit-after-frame=1` 退出时 VMA 仍报未释放的 UI 纹理；30 帧退出 exit 0，验收以 30 帧为准，单帧退出问题单独记。
- `MaterialRuntimeCache` 的共享表键仍是 `asset:<uuid>` 前缀，但参数 JSON 不再进入键；这不违反 M5 的“去掉 `asset:<uuid>:<params>` 空间”。

## 入口

[plan.md](plan.md) · [contracts.md](contracts.md) · [decisions](decisions/README.md) · [checkpoints](checkpoints/) · [material-single-truth.md](material-single-truth.md)

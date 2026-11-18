# 当前状态

更新：2026-11-18（分支 `agent/assets`）。当前阶段、下一步、阻塞与限制只记在这里；历史验收见 [checkpoints](checkpoints/)，材质重设计见 [material-single-truth.md](material-single-truth.md)。

## 当前阶段

- 材质 M1–M4 已验证；**M6a 进行中**：三族 Slang 声明、生成参数、单一 family 注册表一次替换，不保留 PBR-only 或 legacy 分支。
- 资产导入设置：colorSpace 已由 `AssetMeta.settings` 派生，材质槽只挂 `TextureRef`；纹理 GPU 身份改为 `(uuid, effectiveTextureSettingsHash)`，digest 含归一化默认值与 colorSpace，路径加载仍按 `(path, colorSpace)`；`ya asset settings` 的读取 / `--set` 写侧车 / `--apply` 重导入已通，Inspector 未做。
- P8 编辑器闭环、P9 平台矩阵未开始；7.5A 确定性检查未做。

## 下一步

1. **M6a**：收敛 Phong/Unlit UBO，生成三族 authoring params 与注册表，删手写 `MaterialFamilies` 结构；验收见 [material-single-truth.md](material-single-truth.md)。
2. **P8**：先补导入设置的 Inspector 编辑、显式 dirty 状态、非法枚举值拒绝和 external override 写路径。
3. **P9**：Vulkan 平台矩阵，全部通过后用 CAS 替换 main。

## 阻塞与限制

- `AssetMeta::settingsHash()` 仍哈希侧车原始 JSON，只给非纹理解码器；纹理路径使用 effective digest。
- `ya asset settings` 对 external override 只读；Inspector 无编辑入口；colorSpace 拼错等非法枚举值尚未拒绝。
- 已知红：`TextureAssetSlotTest` 旧 fixture 无 resolver；`TerrainResolveEventTest` 2 例。不要改生产类型换测试绿。
- M6a 的验收必须覆盖导入默认值、编辑器预设/地形、companion 与 automation 中的 family 字符串，以及 `./ya package HelloMaterial --smoke-run` 和五根 `ya asset check`。

## 入口

[plan.md](plan.md) · [contracts.md](contracts.md) · [decisions](decisions/README.md) · [checkpoints](checkpoints/) · [material-single-truth.md](material-single-truth.md)

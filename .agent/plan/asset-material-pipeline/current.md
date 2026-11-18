# 当前状态

更新：2026-11-18（分支 `agent/assets`）。当前阶段、下一步、阻塞与限制只记在这里；历史验收见 [checkpoints](checkpoints/)，材质重设计见 [material-single-truth.md](material-single-truth.md)。

## 当前阶段

- 材质 M1–M6 已完成并验证：三族 Slang 声明只写一次；生成 authoring params / 默认值 / 槽位 / family 名；单一 family 注册表；运行时缓存按 params 类型 + 字节比较，不再拼 JSON 源键；旧 `MaterialData` / `ImportedModelData` 已删除。
- 资产导入设置：`FTextureImportSettings` 仍由 `AssetMeta.settings` 派生，材质槽只挂 `TextureRef`；纹理 GPU 身份为 `(uuid, effectiveTextureSettingsHash)`，digest 含归一化默认值与 colorSpace。
- `ya asset settings` 的读取、稀疏侧车写入、`--apply` 重导入已通；external override 可写项目侧 `.ya-meta`，非法枚举值在 CLI 和 Inspector 都拒绝。
- Asset Inspector 已有反射绑定的导入设置表单、Apply & Reimport、外部 override 提示与 dirty 状态；P8 编辑器全链路和 P9 平台矩阵未完成。
- 全量单测 1949 全绿（2026-11-18）。`--exit-after-frame=1` 的 VMA 泄漏已修：待执行的纹理回调改持 `weak_ptr`，槽位是唯一强拥有者；1 帧和 30 帧编辑器都 exit 0，不再有 VMA Leak。
- 性能（debug + validation 的 HelloMaterial，120 帧）：一次场景加载约占 10.5s，其中约 6.5s 是 160 次 `glb-v1` 重复解码。根因是 uuid 解析器 `EngineAssetRefResolver::acquire` 每次新建槽位，没有按资源身份复用；旧 path resolver 走 `acquireModel(path)`，天然共享同一 model 槽位。同一份 profile 里 MeshRendererComponent.mesh 约 7.0s、materials 约 0.9s；稳定帧阶段 ExtractScenes 0.95s、Skybox 解析 0.7s、MainThreadCallbacks 0.65s、Screen pass 0.46s。

## 下一步

1. **资产槽位缓存**（性能前置）：resolver 按 `(refType, uuid)`（纹理再加 effective settings hash）共享槽位，同 identity 的多次 acquire 只解码一次；配一条“同一资源多次 acquire 只解码一次”的回归测试，再用 speedscope 复测 glb-v1 次数与启动耗时。这是当前已定位的最大启动回归，先于 P8。
2. **P8**：在真实编辑器里走 Content Browser → Asset Inspector → 改 colorSpace → Apply → 纹理重导入；补内容浏览器分组/隐藏 meta/错误标记、拖拽、材质 extract/relink/retired、prefab override/Revert、AssetOperations 的移动/改名/删除回归。
3. **P9**：Vulkan 平台矩阵；全部通过后用 CAS 替换 main。
4. 收尾全量验证：`./ya b ya-testing`、`ya-testing`、五根 `ya asset check`、`./ya package HelloMaterial --smoke-run`、真实编辑器启动。

## 阻塞与限制

- `AssetMeta::settingsHash()` 仍哈希侧车原始 JSON，只给非纹理解码器；纹理路径使用 effective digest，二者不要合并。
- 全量 11 个失败已处理：场景哈希按内容迁移更新，路径/解析器用例改成自包含 scope，纹理失败回调等待自己的事件；1949 全绿。不要再把这批失败当成当前状态。
- `--exit-after-frame=1` 的 VMA 泄漏已修；单帧与 30 帧都 exit 0，验收不再需要绕开单帧。
- main `1e39a91a9` 在本机无法直接跑同 workload 的对照 profile：编辑器在 `RenderGraph::importBuffer` 双重 import 断言（DirectionalShadow.SkinningSSBO），游戏模式在 sol2 整数转换处 panic；main 也仍有单帧 VMA 泄漏。仓库里 Oct 24 的旧 profile 是 1054 tick 的 PerfLab 循环，不是同一 workload，只能当参考，不能拿来算重构前后的比值。现在的对照结论来自代码层与调用次数（旧 resolver 按 path 共享槽位，新 resolver 每次 decode）。
- `MaterialRuntimeCache` 的共享表键仍是 `asset:<uuid>` 前缀，但参数 JSON 不再进入键；这不违反 M5 的“去掉 `asset:<uuid>:<params>` 空间”。

## 入口

[plan.md](plan.md) · [contracts.md](contracts.md) · [decisions](decisions/README.md) · [checkpoints](checkpoints/) · [material-single-truth.md](material-single-truth.md)

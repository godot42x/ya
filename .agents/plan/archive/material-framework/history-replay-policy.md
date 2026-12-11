# new-main 历史恢复与材质资产重构策略

## 固定范围

- 新线分支：new-main，起点是共同祖先 039570590228cb9f3df35fc00e6334e67c5d77e7。
- 旧 tip 保留在 refs/backup/material-rebuild-pre-rewind-20261109；完成前不替换 main。
- 不把旧材质/资产实现作为真源搬运。涉及 Material、AssetRef、Resource、材质 shader、材质测试、资源包/导入/依赖索引的提交进入手工重构队列。
- 非资产/材质提交只有在保留实际能力、没有明显重复/失败修复链时才进入恢复队列。分类不等于处置：纯文档进入 fold-docs 审核，不自动 drop；稳定 skills/memories/proposal、上游资产契约与功能验收说明要随对应代码恢复。重复试错、无效占位和已被后续提交完全取代的路径，经逐笔审阅后删除或合并。

## 恢复规则

1. 按依赖图保留可独立审阅的功能步骤；同一方向被并行交错打碎的提交尽量重排相邻。同方向零碎修正合并，已被正确终态取代的无意义中间状态删除。最终不得压成一个 giant commit；也不得按文件数机械拆分或制造提交数量。
2. 每个恢复批次包含 5–10 个有效提交；批次内可以逐个 cherry-pick，批次结束统一构建与验证。
3. 发现冲突或验证失败时，先拆批并定位最小失败提交；必要时用 `cherry-pick --no-commit` 合并有效 hunk，删掉重复/垃圾 hunk，再形成一个可读 checkpoint。
4. 旧入口被新入口完整取代时删除旧文件；首个恢复提交已验证为此类情况：保留 `ya`，删除 `Script/ya.py`、`Script/ci.sh` 和 `makefile`。
5. 每个 checkpoint 必须同时包含对应代码、计划/进度记录和验证证据；不得以纯 `.agents/` 提交制造进度。
6. 提交信息只描述最终代码行为、验证和实际限制；禁止旧分支名、源提交 hash、pick/fold/squash 过程和来源清单。旧分支可能不推送到 origin。来源映射留在计划/本地耐久证据里，不依赖提交信息或远端存在。

## 批次门禁

- 批次前后：`git status --short --branch`、`git diff --check`、提交清单和写入范围核对。
- 构建入口已恢复后，配置使用 `./ya cfg`；目标构建使用 `Script/agent/ya_build.py`，不裸跑并行 xmake。
- 资源/渲染/Shader 改动需要对应单测或设备测试；涉及 GPU 生命周期、描述符、管线或 shader 的批次还必须真实启动应用到约定帧数并以 exit 0 收口。
- Vulkan validation 只有同时设置 SDK 的显式 `VK_LAYER_PATH`、确认日志加载 `VK_LAYER_KHRONOS_validation` 后才可记为通过。
- 失败批次不得靠追加“修正提交”掩盖；在 new-main 内重排、合并或丢弃导致问题的提交，并重新跑同一批次门禁。

## 结束条件

- 非资产/材质恢复队列和资产/材质 P1–P7 重构均完成，所有 checkpoint 有代码、测试、进度和回退引用。
- new-main 的目标测试、真实应用启动和跨后端门禁通过。
- 最终检查 new-main 相对旧 tip 的提交清单、工作区、子模块和产物状态；随后在共享主 checkout 外使用 `update-ref refs/heads/main <new-main> <old-main>` CAS 替换 main。
- CAS 成功后保留旧 tip backup；CAS 前任何失败都只停在 new-main，不污染 main。

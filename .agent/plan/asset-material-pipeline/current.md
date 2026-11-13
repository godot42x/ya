# 当前状态

更新：2026-11-13。

- 阶段：P1 进行中（AssetId、Core 原子写、AssetMeta owner-schema 侧车已提交）。
- 下一步：AssetRegistry（扫描内容根、uuid↔path 两张表、§6.1 诊断；缺 sidecar 时生成并写回 uuid）。
- 阻塞：无。
- 限制：只在独立 worktree 实施，构建只走 ya_build.py；旧分支与旧计划不复用。

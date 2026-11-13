# 当前状态

更新：2026-11-13。

- 阶段：P1 进行中（AssetId、Core 原子写已提交）。
- 下一步：AssetMeta owner-schema 侧车（uuid/subassets/retired/remap，settings 不透明）与 AssetRegistry（扫描、uuid↔path、§6.1 诊断）。
- 阻塞：无。
- 限制：只在独立 worktree 实施，构建只走 ya_build.py；旧分支与旧计划不复用。

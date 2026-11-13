# 当前状态

更新：2026-11-13。

- 阶段：P1 进行中（AssetId、Core 原子写、AssetMeta owner-schema 侧车、AssetRegistry 已提交）。
- 下一步：P1 侧车收尾——原生文档（场景/材质/预制体）顶层 uuid 与编辑器/工具扫描时补写侧车；随后 P1 第 3 步把引用切到 UUID。
- 阻塞：无。
- 限制：只在独立 worktree 实施，构建只走 ya_build.py；旧分支与旧计划不复用。

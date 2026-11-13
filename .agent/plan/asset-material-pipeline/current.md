# 当前状态

更新：2026-11-13。

- 阶段：P1 进行中。
- 已完成（P1）：AssetId（6f13d83c9）、Core 原子文件读写（362ef21ab）、AssetMeta owner-schema 侧车（3b040614e）、AssetRegistry 侧车扫描/两表/诊断（f81081f0f）。
- 下一步：P1 侧车收尾——原生文档（场景/材质/预制体）顶层 uuid、编辑器/工具扫描时补写侧车；随后第 3 步把引用切到 UUID，并落 AssetIndex（边界见 [D2](decisions/D2-registry-index-boundary.md)）。
- 阻塞：无。
- 限制：只在独立 worktree 实施，构建只走 ya_build.py；旧分支与旧计划不复用。

# 每轮开工与收尾

## 开工
- 读 [契约](contracts.md) 对应章节与 [当前状态](current.md)。
- 查代码索引与源码，确认要扩展的已有公共层入口。
- 在独立 worktree 工作，构建只走 Script/agent/ya_build.py。

## 收尾
- 代码、测试、内容改写、代码索引、计划记录同一笔提交。
- 构建与 ya-testing 全绿；证据写进 .verify-logs/<任务>-<随机串>/。
- 改写 current.md 与 progress.md，更新 feature_matrix.json 对应阶段状态。
- 核对 git diff --stat 与未纳入范围的工作区改动。

# 共享工作区的提交纪律

共享 checkout 的 HEAD、索引、工作区都是共用资源。独立 worktree 有自己的 HEAD 和索引，按显式路径暂存并核对 staged diff 即可。
历史事故见 [共享分支 amend](../../../memories/parallel_worker_amend_on_shared_branch.md)。

## 先确认归属

1. 开工记录 HEAD、`git status --short`、`git diff` 与 `git diff --cached`。已有 staging 可能是用户刻意选择的部分 hunk，不能视为可重建缓存。
2. 共享 checkout 同时只允许一个提交 owner。先协调本次文件、hunk、已有 staging 和 HEAD 的维护窗口。
3. 文件混有他人改动、索引归属不清或无法独占提交时，在独立 worktree 从固定基线形成提交，审阅后交 owner 整合；不要清空原 checkout 索引。

## 提交路径

- 独立 worktree：显式 `git add -- <paths>` 或按 hunk 暂存，检查 `git diff --cached` 后提交。
- 已协调的共享 checkout：只有全部 staged 内容都属于本次提交时才直接提交；存在其他 staging 时由 owner 先确定保留和整合方法。
- 只从共享工作区转移自己的改动：审阅 diff 并提取本次补丁，应用到独立 worktree。混合文件不能整文件复制或暂存；重叠 hunk 从基线构造目标内容并逐项核对。

临时索引可以构造独立树，但临时索引上的普通 `git commit` 仍会移动共享 HEAD。原索引相对于新 HEAD 的含义也随之变化，**不能提交后无条件 `git read-tree HEAD`**：它会丢失用户的完整/部分 staging 选择。这里不把临时索引作为共享 checkout 的默认提交方案。

## 保护工作

不使用全树 `git add -A`、restore、reset-hard、clean 或 stash 处理混有他人工作的目录。仅对确认属于自己的路径/hunk 操作；文件名属于任务范围不代表其中所有内容都属于自己。

rebase、amend、merge、switch 和 fast-forward 前，检查是否有未提交工作、staging、未跟踪文件与其他写入者。Git 拒绝覆盖部分修改不等于已替你完成归属保护。

## 收尾核对

- 最终提交只含授权内容；既有工作和原来的 staging 选择仍按约定保留。
- `git status` 干净不证明新文件已入库。看不到的新文件先用 `git check-ignore -v <path>` 排查，案例见 [忽略规则吞源码](../../../memories/ignore_rule_swallows_source_files.md)。
- 索引与 HEAD 不同可能是合法 staging；先检查具体 diff，不根据 mtime、单个 blob 或第一列状态自动“修复”。
- 历史整理见 [主 skill](../SKILL.md)，不在实际修订指导文件时顺便操作仓库历史。

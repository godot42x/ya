---
name: ya-history-rewrite
description: 在已授权范围内整理自己的未发布历史，保护分支、索引和他人工作；共享提交见专题参考。
---

## 何时使用

只在提交整理属于任务范围，且已确认历史属于自己、未发布、无人依赖时改写。未提交内容直接编辑；共享或已发布历史通常用后续修正，确需撤销行为时用 revert。
共享身份不能证明提交归属。只要会改写他人提交、被其他线依赖的历史或归属不明，先形成具体方案和影响说明，不能从“保持历史干净”推导授权。

## 固定基线与隔离

先记录目标分支、原 tip、重写起点、受影响提交与 worktree 状态。不要在共享 checkout rebase/amend；独立、干净且无人共用的 worktree 可直接整理自己的未发布历史。

下面是在线性历史中准备隔离候选的示例；尖括号是需替换的值。含 merge 的历史先选择保持拓扑的方法，不直接套用：

```bash
# 在原仓库记录，整个候选必须包含原 tip 和目标 X
old_tip=$(git rev-parse <目标分支>)
base=$(git rev-parse <X>^)
git branch <备份分支> "$old_tip"
git worktree add -b <候选分支> <独立目录> "$old_tip"
# 在候选目录执行；todo 和 message editor 必须事先准备、审阅
GIT_SEQUENCE_EDITOR=<todo-editor> GIT_EDITOR=<message-editor> git -C <独立目录> rebase -i "$base"
```

不能从 `<X>^` 创建候选再 rebase 同一个起点：那条分支根本不含 X 及其后续历史。X 是根提交时需要 `--root`，不能解析 `X^`。
编辑器使用当前平台可执行的工具；不要照抄不存在的 shell 脚本。冲突只在候选 worktree 处理，保留备份直到核对完成。

## 移动目标分支之前验证

- 仅 squash/reword 等保持内容的整理：比较原 tip 与候选的 tree ID（`git rev-parse <tip>^{tree}`），必须相同。若重排影响行为或中间提交可构建性，补相应检查。
- 修正代码、删除错误实现：最终内容允许改变；审阅 `git diff <old-tip> <candidate>`，差异必须恰好符合授权目标，并跑相关回归。
- 用 `git range-diff`、逐提交 diff 和语义检查核对无关工作。`patch-id --stable` 只提供补丁相似性证据，会忽略部分差异，不能证明逐字节相同或提交元数据保留。
- 反向 `git apply --check` 失败不证明某提交已从最终树消失；后续同区域修改也会使它失败。结合最终源码、调用方和测试判断。

## 落地与工作区同步

`git update-ref <ref> <new> <old>` 的 old-value 比较只能防止分支 tip 被并发移动，**不会同步检出该分支的工作区和索引**。不能把它作为共享 checkout 的收尾命令。

- 已在工作区检出的目标分支：由该 checkout 的唯一 owner 在维护窗口内完成落地，先保护已有修改与 staging；用适合当前状态的 Git 操作同步 HEAD、索引和工作区。不能用 reset-hard 同步混有他人工作的目录。
- 目标 ref 未在任何 worktree 检出，且归属和授权明确时，可在全部验证之后用带 old-value 的 update-ref。先用 `git worktree list --porcelain` 核实检出情况。
- 原 tip 已移动则重新评估候选，不能去掉 old-value 强行落地。
- 无法协调共享 checkout 时保留候选分支和验证结果，交 owner 整合，不冒险切换。

## 冲突与清理

从旧 tip 恢复整个文件前确认整文件就是期望结果，否则会覆盖本次修正。`git reset --hard` 会覆盖 tracked 文件及索引，不会把修改安全地留在工作区。

核对最终范围、无关内容、测试和目标 checkout 状态后，才正常移除干净的临时 worktree 与分支。不默认 `--force`；冲突未解决、工作区脏或验证未完成时保留候选和备份并说明原因。

## 参考

- [共享工作区提交](references/shared-workspace.md)：单一提交 owner、staging 归属、独立 worktree 方案。
- [code-review](../code-review/SKILL.md)：审阅内容和回归风险。
- [code-reorganize](../code-reorganize/SKILL.md)：文件与目录重组。

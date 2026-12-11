# 新对话如何接上调度

目标：在 5 分钟内重建"正在做什么、做到哪、等谁、卡在哪"。

## 读（按顺序，别全量）

1. 根 `AGENTS.md`（构建与 worktree 规则）；
2. `.agents/skills/lead-engineering/SKILL.md`（本模式）；
3. `.agents/plan/AGENTS.md` 的活跃线表 → 只读当前相关线的 `plan.md` 与该线的当前状态文件（新式为 `current.md`，旧线是 `progress.md`）；
4. 需要时再读 `code-review` / `visual-verification` / `ya-build`。

## 查（命令）

```bash
git log --oneline -20                      # main 最近落地的都是什么
git worktree list                          # 有哪些车道、各自在哪个分支
uv run --python 3.12 python Script/agent/ya_worktree.py status  # 槽位 idle/stale、谁在占用
uv run --python 3.12 python -m ya_tools.checks.ya_agent_layering_lint   # 已知架构违规是否在收敛
./ya ci --group gates                      # 当前 main 是否健康
```

## 沿用已知目标

先从当前会话和计划恢复优先级、既定决策及在飞工作，继续已授权事项。只有缺少必要信息或发生超出授权的目标取舍时才问用户；提问前完成独立可推进的工作。

## 重建"在飞的车道"

- `list_agents`：哪些成员还活着、状态如何；**不要 `wait_agent` 等它们**——看状态就把结论报给用户，成员收尾会以新回合回来；
- 每个成员的 worktree：`git -C <wt> log --oneline -3` + `git status --short`；有未提交改动先核对归属和目标，保护现场，不为切换分支制造 WIP 提交；
- 分支落后 main 的，落 main 前 rebase，不要在它编辑中途 rebase。

## 不要做

- 不要因为"可能有帮助"就把全部 plan / skill 读一遍；
- 不要重写已经验证过的检查点；
- 不要在没确认优先级前并行开新车道。
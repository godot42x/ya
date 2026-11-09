# YA 项目落地细节

通用负责人角色见 [engineering-lead](../SKILL.md)。本文件仅约定 YA 的工作区、构建、验收和 main 收敛。

## 车道与归属

- 每条持续工作线一个成员和一个持久 worktree，先查看槽位，能 claim 就不 new，结束 release。
- 临时只读调查通常不建 worktree；临时写任务要有独立范围与适当隔离。
- 共享 checkout 用于读代码、编辑文档和必须单点的操作；代码实现、构建、测试与提交在成员车道。
- Lead 负责 review 和整合，不在成员车道上抢写实现；共享文件指定 owner。
- 派发前核对分支基线、在飞改动、子模块 HEAD 与 gitlink、跨会话归属。

## 构建与实例

- 构建走 `Script/agent/ya_build.py`，窗口测试用 desktop 锁；长驻实例不放锁内。
- 截图与输入只走 `./ya control`，管理好本任务启动的实例。
- 资源和回收细则见 [worktree-first](../../ya-build/references/worktree-first.md)。

## 项目验收

- 核对当前提交、过滤器实际匹配数和可复跑命令；测试集合通过与用户能力正确分别说明。
- 涉及 GPU 资源、描述符或管线时，包含真实应用运行到固定帧并退出的证据。
- 动态 viewport 需要真实动态操作和连续帧，不能用静态截图或日志无 Error 代替。
- Vulkan 校验结论需要实际加载校验层的证据；仅提供层目录或找到 manifest 不等于层已加载。
- 常规 review 见 [code-review](../../code-review/SKILL.md)，图像验收见 [visual-verification](../../visual-verification/SKILL.md)。

## 完整检查点与整合

一笔提交对应一个验收目标，包含实现、测试或验证与 progress。自己的记录、注释和统计更正折回自己的未合提交；保持他人工作完整。

合入前检查 `git log --oneline --stat main..HEAD`。只有台账、修上一笔命名、拆开的实现与测试，应折回对应目标。

1. 成员在自己的车道完成 rebase 和必要验证，确认只重写自己的未合提交。
2. Lead 在 main 全局锁内只 ff 精确已审 hash，保留成员后续未审工作。
3. 落地后跑 `./ya ci --group gates`，再继续下一项已授权目标。

提交使用临时索引和显式路径，提交后核对范围并同步真实索引；见 [shared-workspace](../../history-rewrite/references/shared-workspace.md)。

## 方向、异常与恢复

改变方向的结论当轮写入 plan / direction，并在交接中声明优先级。既定目标内的常规技术判断由 Lead 承担。

| 现象 | 处置 |
| --- | --- |
| 传输失败或成员无收尾 | 核对实际状态、提交、工作区和日志，再续接，避免重复实现 |
| 持续端点故障 | 按 runtime 能力切换原成员路由后续接 |
| 上下文失效、反复偏离 | 收窄目标或换 fresh 成员接手同一 worktree，并记录原因 |
| 分支落后 main | 保护在飞改动，完整 checkpoint 形成后 rebase，避免 WIP 进度提交 |
| untracked 阻碍合入 | 核对来源和双方内容，只处理已确认属于自己的临时产物 |
| 子模块 HEAD 与 gitlink 漂移 | 按 worktree repair 流程修复 |

派发模板见 [brief-template](brief-template.md)，新对话接手见 [session-start](session-start.md)，成员上下文与 worktree 生命周期见 [worktree-and-context](worktree-and-context.md)。

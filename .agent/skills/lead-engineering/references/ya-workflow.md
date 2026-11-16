# YA 项目落地细节

通用负责人角色见 [lead-engineering](../SKILL.md)。本文件仅约定 YA 的工作区、构建、验收和 main 收敛。

## 车道与归属

- 每条持续工作线一个成员和一个持久 worktree，先查看槽位，能 claim 就不 new，结束 release。
- 临时只读调查通常不建 worktree；临时写任务要有独立范围与适当隔离。
- 共享 checkout 用于读代码、编辑文档和必须单点的操作；代码实现、构建、测试与提交在成员车道。
- Lead 负责 review 和整合，不在成员车道上抢写实现；共享文件指定 owner。
- 派发前核对分支基线、在飞改动、子模块 HEAD 与 gitlink、跨会话归属。

## 构建与实例

- 构建走 `./ya` 或同服务的 `Script/agent/ya_build.py`，窗口测试用 desktop 锁；长驻实例不放锁内。
- 截图与输入只走 `./ya control`，管理好本任务启动的实例。
- 资源和回收细则见 [worktree-first](../../ya-build/references/worktree-first.md)。

## 项目验收

- 核对当前提交、过滤器实际匹配数和可复跑命令；测试集合通过与用户能力正确分别说明。
- 涉及 GPU 资源、描述符或管线时，包含真实应用运行到固定帧并退出的证据。
- 动态 viewport 需要真实动态操作和连续帧，不能用静态截图或日志无 Error 代替。
- Vulkan 校验结论需要实际加载校验层的证据；仅提供层目录或找到 manifest 不等于层已加载。
- 常规 review 按 [code-review](../../code-review/SKILL.md) 核对正确性、失败、生命周期与回归，再看设计边界；C++ 风格见 [cpp-style](../../cpp-style/SKILL.md)，架构约束引用已批准条款；图像验收见 [visual-verification](../../visual-verification/SKILL.md)。

## 完整检查点与整合

一笔提交对应一个验收目标。实现相关的测试、验证和状态随该目标收敛；独立设计、文档与工具修正可单独交付。整理自己的未合历史前核对授权、归属和依赖。

### 落点：按“是否被别的线依赖”分两类

“一个 section”= 计划里的一个阶段（如 P1），或一组同目标的 checkpoint。

| 类别 | 例子 | 什么时候进 main |
| --- | --- | --- |
| 地基 | 公共身份与序列化基线、Core 能力、构建与门禁脚本、入口与注册、跨模块契约 | 验证通过即落，单笔小批都可以：它是其他线的坐标系 |
| 线内需求 | 只消费本线自己实现的步骤（某阶段的命令面、闭包、导入器、面板） | 留在本线分支，整个 section 完成后一次 ff 进 main |

- 判据：别的线看不到它，会不会在旧模型上重复实现或返工？会 ⇒ 属于地基，先落。
- 线内提交不逐笔落 main。不同线的提交交替进 main 会让 review 无法按线读，也把 rebase 窗口摊到全场。
- 决策文件（`decisions/`）是其他线的输入：改变共享模型的决定当轮落 main，可以单独一笔，但不夹带进度与台账；本线仍在飞、且暂时没有第二条线依赖它时，随下一个地基或 section 落即可。
- 派发前核对：本线要建在上面的地基（身份、契约、入口）是否已在 main。不在就先把它作为地基提交落下；来不及就在 brief 里写明基线分支，不能让成员在旧架构上开工、事后整段丢弃。

### 合入：section 完成时一次 ff

1. 在自己的车道同步当前 main 并验证。仅自己的未发布且无人依赖的历史可 rebase；共享或已发布分支选择不改写他人历史的同步方式。保护在飞改动，不在编辑中途切换。
2. main 新增相关地基后，通知受影响成员，并在 brief 中给出基线和迁移点。各线在适当 checkpoint 同步，不能以更新基线为由改写共享历史。
3. Lead 按线读 `git log --oneline --stat main..HEAD`，确认每笔对应一个验收目标、台账噪音已折回。
4. main 全局锁内只 ff 已审的精确 tip，不夹带未审工作。
5. 落地后跑 `./ya ci --group gates`，再继续下一项已授权目标。
6. 落地前核对成员是否真的按工作区规则做（文字规则没人替它执行，只有这三样能当证据）：`git worktree list` 里它的槽位是否已 `release` 或有归属说明；它提交的 `--stat` 里有没有本线之外的文件；共享 checkout 的 `git status` 是否仍只有用户自己的改动。任一项不对，先问清再落。

独立 worktree 使用显式路径提交；共享 checkout 指定提交 owner，保留已有 staging 选择。归属不清时在独立 worktree 形成提交，见 [shared-workspace](../../history-rewrite/references/shared-workspace.md)。

## 方向、异常与恢复

改变方向的结论当轮写入 plan / direction，并在交接中声明优先级。既定目标内的常规技术判断由 Lead 承担。

| 现象 | 处置 |
| --- | --- |
| 传输失败或成员无收尾 | 核对实际状态、提交、工作区和日志，再续接，避免重复实现 |
| 持续端点故障 | 按 runtime 能力切换原成员路由后续接 |
| 上下文失效、反复偏离 | 收窄目标或换 fresh 成员接手同一 worktree，并记录原因 |
| 分支落后 main | 保护在飞改动，核对历史归属与依赖，在适当 checkpoint 同步基线 |
| untracked 阻碍合入 | 核对来源和双方内容，只处理已确认属于自己的临时产物 |
| 子模块 HEAD 与 gitlink 漂移 | 按 worktree repair 流程修复 |

派发模板见 [brief-template](brief-template.md)，新对话接手见 [session-start](session-start.md)，成员上下文与 worktree 生命周期见 [worktree-and-context](worktree-and-context.md)。
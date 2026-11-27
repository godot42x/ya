# Profiling、构建状态与资源并发

Profiling 入口见 [profiling](../../profiling/SKILL.md)，trace 分析见 speedscope-analysis。

```bash
./ya cfg --mode profile
./ya run HelloMaterial -- --exit-after-frame=300 --log-level=warn --log-detail-level=error
```

模式不同的并行任务使用独立 worktree；cfg 修改 checkout 级配置，不因输出目录不同而隔离。

## 当前机制

| 资源 | 机制 | 入口 |
| --- | --- | --- |
| checkout 的配置、构建与产物读取 | `ya_tools.build.lease`，写独占、读共享 | `./ya cfg/build/test/package/control` 的相应工作流 |
| 全机编译预算 | `ya_tools.build.service` 申请 machine 槽位，XMake 决定默认 jobs | `./ya b` 或 `Script/agent/ya_build.py` |
| 桌面、焦点与指针 | desktop 锁 | windowed test runner、需要桌面的有限运行 |
| main 整合 | main 锁与明确的提交 owner | 只在整合窗口使用 |

旧 `ya_lock.py` 的 build 目录锁是单 checkout 命令互斥，不等同于 checkout lease。手工包旧锁不能替代服务的配置事务，也不能把长驻编辑器或 control 实例整个放进有限命令锁。

```bash
export YA_AGENT_NAME=<line>
Script/agent/ya_lock.py status
Script/agent/ya_lock.py status desktop
Script/agent/ya_lock.py --kind machine status
xmake test-windowed
xmake test-windowed-present
```

窗口测试 action 自带 desktop 锁，不要手工套同一锁。present 测试需要真实上屏条件，不能默认无人值守运行。
冷构建的并发根据机器负载和实际预算调整；统一从服务进入，不另建某台机器专属的全局锁路径。

## 初始化与共享内容

新 clone 走 `./ya setup` → `./ya doctor` → `./ya cfg`。cfg 不安装子模块或 SDK。受管 worktree 的 bootstrap/repair 见 [worktree-first](worktree-first.md)。

- Git 子模块在各 worktree 中保持真实目录；每个 checkout 自带模块仓（从主 checkout 本地 clone），内容停在 index 的 gitlink。不把 gitlink 路径变成指向主 checkout 的软链接，不用 skip-worktree 掩盖漂移，也不共享模块仓（共享会带来一个被所有 checkout 改写的 `core.worktree`）。
- Vulkan SDK 可按当前 setup 脚本共享，xmake 包复用其包缓存；不能因此声称所有缓存都位于仓库内。
- `build/` 和 `.xmake/` 各 checkout 独立；共享对象缓存不保证跨路径命中。空间占用、命中率和耗时需要在当前机器测量。
- release 释放槽位归属并保留热构建。只有确需释放磁盘、分支已整合且无在飞工作的槽位才回收，不合并即删。

历史软链接子模块、cfg 自动 setup 和构建树播种实验不作为当前初始化方案。不要据此修改标准 Git 状态或清理别人的缓存。

自动化运行的焦点、实例 owner、端口与停止方式见 [launch-modes](launch-modes.md)。只处理本任务拥有的实例，不按进程名全机清理。

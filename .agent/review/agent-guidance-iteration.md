# Agent 指导文件迭代记录

基线：`73b986af1`。范围为已授权的指导文件与对应结构检查、提交门禁；没有修改 Engine 实现或已批准 architect 规则。根入口、路由、专题细节与工具适配分别承担各自职责。

## 完成的修正

| 原问题 | 本次落地 |
| --- | --- |
| 一般审查被路由到崩溃技能，风格成为架构权威 | skills 索引统一路由；code-review 先检查正确性、失败/生命周期与回归；cpp-style 聚焦实现与所有权 |
| 行数、复用次数、净删行、提交/回合配额替代判断 | 改为具体目标、依赖、影响和验证；负责人、brief 与长程纪律同步 |
| 未说明 owner 就推荐共享指针或返回引用 | 补独占/共享/借用的类型选择，明确引用失效、捕获与异步边界 |
| GPU 生命周期只说“活到 execute”或默认 shared_ptr 安全 | 新增资源生命周期参考，区分 CPU 参数读取、record/submit 消费和 GPU 完成 |
| 从 X 父提交创建候选却试图整理 X；共享索引收尾覆盖 staging | 候选从固定原 tip 创建；先验证 tree/预期差异；共享提交单一 owner；说明临时索引、CAS 与 checkout 同步限制 |
| 文档提交被否决，门禁要求未构建的 GL，标题限制漂移 | 独立文档允许；72 字符；Vulkan 声明或具名豁免；明确门禁只验证格式、不执行命令 |
| 构建入口、锁、缓存与回收建议互相冲突 | 统一服务、checkout lease、机器槽位和 desktop 边界；setup/doctor/cfg 分开；持久 worktree 释放与删除分开 |
| 旧 RenderRuntime、GL、缓存/图像实验被当成当前能力 | 按当前源码定位 RuntimeRenderContext/RenderDeviceState；Vulkan-only；历史实验标条件与适用范围 |
| 工具适配残留失效命令和权限参数 | Cursor/Copilot 指向统一入口，按宿主实际工具和权限运行；review 可读必要调用方上下文 |
| lint 覆盖不到工具入口，却暗示能证明内容正确 | 扩展根入口、CLAUDE、plan/AGENTS、Cursor/Copilot 的路径、链接和路由指针检查；声明结构检查边界 |

已批准的 architect 正文、状态和批准流程保持原样。独立设计修正的交付许可不等于批准修改既有条款。

## 验证结果

正式入口：

```bash
./ya lint --only docs-index --only docs-index-selftest --only commit-gate-selftest
```

结果：3 passed，0 stale，0 failed，0 environment。直接 unittest 共 22 项通过：文档检查 12 项、提交门禁 10 项。
提交门禁的轻量 `--self-test` 为 5/5。改动的 6 个 Python 文件在仓库声明的 Python 3.12 下解析通过；`sh -n .githooks/commit-msg` 与 `git diff --check` 通过。launch 检查通过（82 个工具）；既有 `ya_lock_selftest.py` 的无效转义 SyntaxWarning 未在本次修改范围内。

测试覆盖文档独立提交、72/73 边界、缺失/失败/空验证声明、Vulkan-only、豁免、旧消息不参与 index-only 判断、GPU 目录内 Markdown、历史成功双后端声明、工具入口 lint 触发和脚本执行位；文档用例覆盖 Cursor/Copilot 的坏链接、失效脚本、系统 Python 示例与路由指针。

另在一次性 Git 仓库复现实验：

1. 原 checkout 同一文件同时保留 staged 和 unstaged 改动，记录 index 字节及两份 diff。
2. 独立 worktree 形成 X、Y 两笔提交，再从固定原 tip 建候选。
3. 候选交互 rebase 将两笔合为一笔，比较原 tip 与候选的 tree ID。
4. 结果：2 → 1，最终 tree 相同；原 checkout 的 index 字节、staged/unstaged diff、stage blob 与 HEAD 全部不变。

实验在临时仓库执行，本仓库未暂存、提交或改写历史。

## 保留的边界

- 文档 lint 仍有原有 10 项历史 progress 体量 debt，无新增结构违规。
- 结构 lint 不验证 prose 语义、当前 API 符号、所有指令是否重复、后端能力或验证声明真实性。
- 提交门禁的文档 lint 读取当前 checkout；不声称校验了 staged 文档快照。
- 本次未构建引擎、运行 GPU/桌面用例或验证 Windows；这些不由工具单元测试证明。

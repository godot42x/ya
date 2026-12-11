# lint 候选裁决（2026-12-08）

`Script/ya_tools/checks/ya_lint_candidates.py` 的 `SIGNALS` 是「已经上线过一次的形态」索引。
每个形态只有两条出路：进 `RULES`（`ya_tools/checks/ya_agent_commit_gate.py`），或在这里被裁定一次。

在此之前，裁定只存在于做出它的那个会话里：`const-cast`、`catch-all`、`reinterpret-cast` 三条从建索引起
一直没有人记录过结论。机制在跑，产物没留。

现在由 `lint:lint-candidates-settled`（`Script/ya_tools/checks/check_lint_candidates_settled.py`）判红：
一个形态既没有覆盖它的 `RULES`、在下表里也没有裁定，就是红；裁定成「采纳」却没有对应的 `RULES` 也是红。
决定记在表格第二列，值只接受 采纳 / 拒绝 / 退役。

## 裁决

| 形态 | 决定 | 日期 | 理由与再入条件 |
| --- | --- | --- | --- |
| const-cast | 拒绝 | 2026-12-08 | 现有 79 处、31 个文件，同一目录最多 3 处，没有一起缺陷能追到 `const_cast`。它在这个仓里多是 const-correct C API 的转接，不是「所有权没建模」的标志。按 `RULES` 的规则生命周期（先有事故再加规则），没有事故就不加。再入条件：出现一次因为 `const_cast` 改到不该改的对象而导致的缺陷，优先看撤销与序列化路径。 |
| catch-all | 拒绝 | 2026-12-08 | 现有 21 处、16 个文件，集中在必须吞的边界：`TaskQueue` 的 worker 用 `set_exception` 加置 `Failed`，Lua 绑定先销毁内联参数再 `rethrow`。形状本身合法；违规形态是「catch 之后既不记录也不抛出」，那是语义判断，归 [SYS-PROTO-01](../architect/system.md)（失败出口具名化）与 review，不是形状 lint。再入条件：出现一次 catch 之后静默吞掉的缺陷。 |
| reinterpret-cast | 拒绝 | 2026-12-08 | 现有 115 处、52 个文件，集中在 RHI/Backend 的句柄与 create-info 链、编辑器消息分发，都是 ABI 与句柄边界。全局 warn 会让每笔提交写一行豁免，豁免数会远超命中数，正是规则生命周期里「waivers 多于 hits 就降级或退役」的判据。收敛到「非 backend、非消息分发」需要一张会漂移的目录白名单，收益不抵。再入条件：出现一次 backend 之外的 `reinterpret_cast` 类型混淆缺陷。 |

`manual-reflection`、`ui-attach`、`todo-owner` 已在 `RULES` 里生效，不在此重复。

## 下一次怎么用这张表

`ya_lint_candidates` 出现新形态时，按 [code-review 的「从纠正到规则」](../skills/code-review/SKILL.md) 判一次，
把结论写成上表的一行。裁定成「采纳」的那一刻，规则要同时进 `RULES`，否则门禁会拦住它。

## 验证

```bash
uv run --python 3.12 python -m ya_tools.checks.check_lint_candidates_settled          # 3 shape(s) settled
uv run --python 3.12 python -m ya_tools.checks.check_lint_candidates_settled --self-test  # 6/6
```
# lint 的流程：谁在哪一层判什么

45 项检查挤在一张表里、靠人记得跑，是这套流程此前最大的问题：规则写了，然后没人执行。
现在分工由**行本身能判什么**决定（`_derive_kind`），执行由**提交动作**保证（`pre-commit`），
不再依赖 agent 或人的自觉。

## 三个入口

| 入口 | 时机 | 跑什么 | 实测 |
| --- | --- | --- | --- |
| `commit-msg` 门禁 | 每次提交 | 新增行规则（typedef / TODO / vfs-bypass） | 0.16s |
| `pre-commit` 门禁 | 每次提交 | static 档 23 行 + 棘轮判定 | 4–5s |
| `./ya lint --stage all` / `./ya ci` | 收尾、CI | 45 行（含审计与套件） | 20s |

两个 hook 都由 `./ya setup`（`ya_tools.environment.install_git_hooks`）设置 `core.hooksPath`，
不需要谁记得安装。`--no-verify` 能跳过它们，所以 CI 必须复跑全量；`commit-msg` 的
`--range` 审计会在 `./ya ci` 重放 `main..HEAD`，跳过的那次提交仍会被看到。

## 门禁判"变差"，不判"红"

如果门禁在存量红上失败，一周内所有人都会加 `--no-verify`（本仓库有过这个疤：一个永远
满足不了的 hook，和一条红到没人看的检查）。所以 `./ya lint --gate` 对照 `KNOWN_RED` 判：

| 情况 | 结果 |
| --- | --- |
| 某行失败且不在 `KNOWN_RED` | 拒绝提交，打印该检查自己的输出尾部与 fix |
| 某行失败且在 `KNOWN_RED` 且未到期 | 放行，打印 owner 与到期日 |
| `KNOWN_RED` 条目已过到期日 | 拒绝提交 |
| `KNOWN_RED` 条目现在通过了 | 拒绝提交，要求删掉条目（名单只减不增） |
| STALE（生成物落后） | 只警告：修法是跑生成器，不是改代码 |
| ENV（本机跑不了） | 只警告 |

条目形如 `("owner", "理由", "YYYY-MM-DD")`，写在 `Script/ya_tools/checks/__init__.py` 的
`KNOWN_RED` 里；`lint-registry` 行会拒绝缺字段或格式不对的条目。

## 四种 kind

| kind | 判什么 | 判定规则 | 现状 | 单次耗时（实测） |
| --- | --- | --- | --- | --- |
| `tree` | 整棵树的一致性 | 默认 | 19 | 0.13–2.2s |
| `freshness` | 生成物落后于来源 | `failure == "stale"` | 4 | 0.13–0.23s |
| `audit` | 这台机器的状态，需构建或桌面 | 声明了 `python-env` 之外的 need | 6 | 3–17s |
| `suite` | 工具链自己的测试 | 脚本名 `test_*` / `*_selftest` | 16 | 0.1–12s |

static 档 = `tree` + `freshness`（23 行，并行 4–5s，串行约 9s）。最慢的三行是
`reflected-enum-text` 2.2s、`vfs-file-io` 0.9s、`capability-gate-selftest` 0.8s；
其余都在 0.4s 以内。

作用范围按行分组（未来做路径作用域的依据）：文档（`.agents/`、`*.md`）、Python 工具
（`Script/`）、引擎源码（`Engine/Source/`）、着色器（`Engine/Shader/`）、构建（`xmake.lua`、
`xmake/`）、生成物（缓存表、locale、布局文档）。

## 加一项检查

1. 能只判"新增行"的，写成 `ya_agent_commit_gate.py` 的规则（0.16s，最便宜）。
2. 其余写脚本，在 `CHECKS` 加一行；kind 由脚本名与 need 推导，不必填。
3. 跑 `./ya lint --only <name>`、`./ya lint --gate`，确认它在预期档里、且 static 仍 ≤10s。
4. 若它一上来就是红的，加 `KNOWN_RED` 条目并写清 owner 与到期日——不要让它变成永久红。

## 不要做的事

- 不要用"慢名单"或运行期计时决定档位：前者与脚本改名脱节，后者让门禁非确定。
- 不要把套件塞回 lint：它们要构建、分钟级，`./ya ci` 已经跑。
- 不要为了压时间关检查；改档位可以，删检查要说清它证明了什么。
- 不要把门禁只做成本地 hook：跳过它的那次提交，必须由 CI 兜住。

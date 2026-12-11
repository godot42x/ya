# Agent Workspace

先读仓库根 `AGENTS.md`，这里只负责二级路由。默认不要一次性加载全部内容。

## 入口原则

- 任务明确：直接进入对应单个 skill。
- 任务不明确：先读 `./skills/soul/SKILL.md` 做澄清。
- 只有遇到历史坑、回归、相似故障时，才读 `./memories/*.md`。
- `review/` 存放一次性审查报告，不属于默认上下文。
- `misc/` 只有一份异步加载调研报告，不是规范来源。
- `proposal/` 只存放提案草稿，不是规范来源。

## 症状 → 规则（结果不对但没报错时，先查这里）

这里不放规则本身，只放“这条症状该去哪读”。列的判断依据是同一条：**会报错的错会自己浮出水面，静默的不会**。

| 症状 | 去哪读 |
| --- | --- |
| 截图/回归里所有档位的图完全一样 | [ya-build 排障](./skills/ya-build/references/troubleshooting.md) 的「截图/回归里所有档位的图完全一样」 |
| 开关确实打开了、值也写进去了，画面 0 差异 | [visual-regression](./skills/visual-verification/references/visual-regression.md)：`set_editor_config_value` 是 doc-only |
| 改完 Render 代码、构建也成功，截图还是旧画面 | [ya-build](./skills/ya-build/SKILL.md) 核心规则第 7 条：编辑器 exe 是 `ya-runtime`，不是那个库 |
| `control start` 报 `<target> is out of date with this build` | 同上；正解是 `./ya control start --build` |
| 提交被门禁拦（缺 `Verified:`、export 契约变动） | [project-init](./skills/ya-build/references/project-init.md) 的提交门禁一节 |
| 截出来的图里有面板或文字，换机器就不可比 | [visual-verification](./skills/visual-verification/SKILL.md)：截图场景不得带 Game UI |
| 测试 XML 全绿，但进程退出码不是 0 | 窗口/设备类用例必须同时核对 exit code 与 XML，见 `./memories/` 里对应条目 |
| 改了公共头或签名，编译过、运行才炸 | [cross-platform](./skills/cross-platform/SKILL.md) 与构建 skill 的「强制重链」 |
| 配置里明明加了 flag，行为却没变 | [ya-build](./skills/ya-build/SKILL.md) 开头：唯一可信证据是它实际执行的那行命令行 |
| 文档引用了源码里的名字，担心已经过期 | 下面「维护规则」加 `./ya lint --only agent-symbol-refs` |


## 目录

- [代码索引](./code-index/README.md)：按功能定位所属模块、公共声明与实现入口
- [架构契约](./architect/README.md)：整体应用与各职责域的设计条款，规则变更需用户批准
- `./skills/AGENTS.md`：skill 索引
- `./memories/AGENTS.md`：memory 索引
- `./plan/`：阶段性计划与进度，先读 `./plan/AGENTS.md`
- `./misc/`：仅保留一份调研报告

## 路由

skill 的路由与优先级只有一份：[skills/AGENTS.md](./skills/AGENTS.md)。这里只负责目录，不重复技能清单。

## 维护规则

- 稳定规则优先写 skill。
- 历史坑优先写 memory。
- 阶段性状态优先写 plan。
- 若某条信息不是“当前默认路径”，不要留在顶层入口。
- 引用源码里的名称（方法名、配置键、构建目标、拒绝信息原文）时，同时给出能判红的检查
  （例如 `./ya lint --only agent-symbol-refs`）或写明同步义务；读到已经对不上的条目当轮同步，
  不留过期指向——被信任的错文档比没有文档更坏。

## 交付与记录

以用户目标和验收判断完成状态，不用提交数量、代码行数或文档扩展名判断进展。
实现相关的计划记录随实现收敛；独立文档或设计修正可以单独交付。发现偏离时先收敛影响，说明具体差距并调整。
提交前核对实际 diff、验证结果、未完成项和其他人的工作；staging 归属按根 Git 约定执行。
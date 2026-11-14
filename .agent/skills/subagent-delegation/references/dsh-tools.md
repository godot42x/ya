# DSH 工具映射

本文件是 [../SKILL.md](../SKILL.md) 的 harness 绑定。换 harness 时只换这一份，判断与内容不动。

## 概念 → 工具

| 概念 | DSH | 说明 |
| --- | --- | --- |
| 新开 | `subagent` | 不共享上下文；`name` 取短横线小写，之后用它定点消息 |
| 分叉 | `subagent_fork` | 继承本会话已完成回合，不含进行中的这一轮 |
| 续接 | `send_message(agent, ...)` | 运行中的成员在下一步读；空闲成员被唤醒开新回合 |
| 查看成员 | `list_agents` | 只给名字/状态，不表示任务完成与否 |
| 改模型 | `switch_agent_model(target, provider, model)` | 对一个已存在的成员改道，下一步生效；只有直接上级能改 |
| 等结果 | 不需要 | 成员完成会以新回合自动投递；不要 `wait_agent` 阻塞，也不要重复催问 |

## 路由与模型

- 成员的 provider/model 由**会话 allowlist** 决定：派发时不传 `provider`/`model`，传了也只按 allowlist 校验。
- 端点耗尽（额度、密钥、代理、持续 4xx/5xx）时不要放弃成员、也不要另起一个重做：先改道，再让它从断点继续。
- 需要不同模型时先建成员再改道，不要为了换模型新开一个。

## 派发时长与暂停

- 派发是异步的：派完就结束当前回合，把运行机会让出去，收到交付再做 review。
- 用户中途改方向时，用 `send_message` 把新决定发给成员，而不是等它交付再推翻。

## 历史

Cursor 时代的 `resume` 参数、`Composer not found`、model fast 变体、`.cursor/agents/`
硬规则、`run_in_background` 与 `required_permissions` 已不适用，取证归档在
[cursor-era-notes.md](cursor-era-notes.md)。

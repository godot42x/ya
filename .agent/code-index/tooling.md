# 开发工具功能入口

[返回总入口](README.md)。这里只列已核对的工具入口，规则说明仍以对应 skill 为准。

| 功能与职责 | 执行入口 | 回归验证 |
| --- | --- | --- |
| Agent 文档路由与链接检查；代码索引的源码路径、模块页可达性、体量和行号引用检查 | [文档检查器](../../Script/ya_tools/checks/ya_agent_docs_lint.py) | [代码索引检查用例](../../Script/ya_tools/checks/test_agent_docs_lint.py) |

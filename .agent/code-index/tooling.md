# 开发工具功能入口

[返回总入口](README.md)。这里只列已核对的工具入口，规则说明仍以对应 skill 为准。

| 功能与职责 | 执行入口 | 回归验证 |
| --- | --- | --- |
| Agent 入口与适配文件的路由指针、链接、脚本路径和结构检查；代码索引可达性与体量检查 | [文档检查器](../../Script/ya_tools/checks/ya_agent_docs_lint.py) | [结构检查用例](../../Script/ya_tools/checks/test_agent_docs_lint.py) |
| 提交标题、Vulkan 验证声明、指导文档检查触发与入口执行位 | [提交门禁](../../Script/ya_tools/checks/ya_agent_commit_gate.py) | [临时仓库回归](../../Script/ya_tools/checks/test_agent_commit_gate.py) |
| 把 `ya-ui-render` 的布局 manifest 投影为可定位、可 hover 检查的静态 HTML | [ya_ui_to_html.py](../../Script/ya_ui_to_html.py) | `ya-ui-render <doc> -o <dir>` 后运行脚本 |

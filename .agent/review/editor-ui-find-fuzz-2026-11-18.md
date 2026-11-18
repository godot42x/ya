# R2 fuzz 批判：EditorUiFindApi（editor.ui.find）

## 结论

oldmain 的 API 形状可复用，不能直接搬文件：
- oldmain 的 `EditorWindowSession::chromeTree()` 在当前 main 叫 `tree()`；
- oldmain 的 `ScriptApiRegistry` 有 `unregisterFunction`，当前 main 没有，直接编译不过；
- oldmain 的 `ScriptApiUiDomainTest` 还依赖 `ScriptApiGameUi` / `GameUIHost.attachScriptApis`，当前 main 没有 game.ui.* 域，测试要改成只测 editor.ui.find；
- 窗口树 resolver 的默认窗口 id 当前是 `kDefaultEditorWindowId = 1`，与 API 的 window=0 语义要显式映射。

## 风险与处理

### F1（中）：重复注册会保留捕获死 owner 的 callable
`registerFunction` 遇到同名只打 error 并保留旧 callable。模块重载/测试重复 register 时，旧 lambda 仍捕获旧 `EditorModule`。
**处理**：注册前先 `unregisterFunction("editor.ui.find")`，把重注册定义为替换。

### F2（中）：窗口存在但 chrome 未建好不能返回空列表
这是 oldmain API 注释强调的三态。当前 resolver 按 `session->tree()` 判断：
- 找不到 session → `NotOpen`；
- tree 或 root 为空 → `NotReady`；
- 否则 `Ready`。
调用方（脚本/自动化）收到显式错误，空列表只表示“没有匹配”。

### F3（低）：注册时机
在 `EditorModule::onAttach` 末尾注册，窗口已 `bind`；默认窗口的 surface tree 在第一次 tick 前可能仍无 root，因此 resolver 返回 `NotReady` 是正常状态。`onStop`/`onUnload` 注销，编辑器关闭后命令不存在。

### F4（低）：窗口 id 0 映射
API 的 `window=0` 表示默认窗口；resolver 中映射到 `kDefaultEditorWindowId`。测试覆盖 0→1。

### F5（低）：测试不能保留 oldmain 的 game.ui 部分
当前 main 没有 `ScriptApiGameUi`；只搬 editor 域 5 条用例，避免引用不存在的 API。

## 实现范围

- 新增 `GameEditor/UI/Shell/EditorUiFindApi.h/.cpp`（按当前 `tree()` 与 `UiWidgetSearch` 适配）
- `ScriptApiRegistry` 增加 `unregisterFunction`
- `EditorModule::onAttach` 注册 resolver；`onStop`/`onUnload` 注销
- 新增 `EditorUiFindApiTest` 5 条用例
- 验证：`EditorUiFindApiTest 5/5`；编辑器 1 帧 smoke 退出 0

## R2 实现状态（2026-11-18）

按本审查完成：EditorUiFindApi + ScriptApiRegistry::unregisterFunction + EditorModule 注册/注销 + 6 条测试，
已合入 main。全量 1977 PASSED（排除已知 GUIWindowManager Vulkan surface 环境用例），编辑器 1 帧 exit 0。

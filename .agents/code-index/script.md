# Script 功能入口（Lua 后端）

脚本是资产：场景与组件用资产 UUID 引用 `.lua` 文件，`require` 用脚本头部声明的逻辑名。
Lua 状态、绑定与实例生命周期在 `Engine/Source/Framework/Script/Lua/`，ECS 只持有
`ScriptInstance`（不含 sol 头）。

| 要找的能力 | 公开头 / 源码 |
| --- | --- |
| Lua 状态、脚本实例加载/回调/属性捕获 | `Engine/Source/Framework/Script/Lua/0_include/Script/Lua/LuaScriptingSystem.h` |
| `require` 模块索引与自定义 searcher | `Engine/Source/Framework/Script/Lua/0_include/Script/Lua/LuaModuleSearcher.h` |
| 脚本资产引用类型与 sidecar 身份 | `Engine/Source/Framework/Script/Lua/0_include/Script/Lua/LuaScriptAssetRef.h` |
| `AssetPath` 脚本绑定 | `Engine/Source/Framework/Script/Lua/0_include/Script/Lua/LuaAssetPaths.h` |
| 脚本属性预览（编辑器，无场景） | `Engine/Source/Framework/Script/Lua/0_include/Script/Lua/ScriptPropertyPreview.h` |
| 测试用状态与脚本构造 | `Engine/Source/Framework/Script/Lua/0_include/Script/Lua/LuaTesting.h` |
| 场景/组件的脚本行 | `Engine/Source/Framework/ECS/Systems/0_include/ECS/Systems/ScriptInstance.h` |
| `world` 视口与屏幕↔世界查询 | `Engine/Source/Applications/GameRuntime/0_include/GameRuntime/Render/RuntimeGameViewProducer.h` |

## 模块导入

- 每个可被导入的 `.lua` 在文件头部写 `--- @module <name>`；名字是点分隔的 Lua 标识符。
  名字是身份，文件位置只是存储：移动文件不改调用方。
- 扫描根是 `Engine://Content/Lua` 与整个 `ProjectContent://`。`---@meta` 文件（LuaLS 存根）
  会被跳过；其余 `.lua` 必须有声明。重名、非法名、缺声明在构建索引时成为 problem。
- 命名空间按来源划分：引擎内容只能声明 `engine.*`，项目内容不能占用 `engine.*`。
- searcher 插在 `package.searchers` 的 preload 之后、path searcher 之前，按索引从 VFS
  读源码并编译。`package.path` 不再追加 engine/project 根；未声明的名字在 `require`
  错误里列出已知模块。
- 索引是运行时派生数据（`LuaModuleIndex`），唯一的名字来源就是文件头部，不维护手工清单。
  它在安装 searcher 时扫描 VFS 形成快照，随后由该 Lua 状态持有；之后新增或改名模块需要新的
  状态（编辑器重启会话）才能被 `require` 看到。
- problem（缺声明、重名、非法名、命名空间越界）由 `LuaModuleSearcherTest` 对引擎内容和全部
  示例项目判红；运行时安装 searcher 时打印错误但不阻止启动。

## world 视图查询

`world.viewSize` / `viewAspect` / `screenToWorld` / `worldToScreen` 是游戏视口
`RuntimeGameViewProducer` 的反射块投影，不再经过 `GameplayScriptContext` 的中转字段。
窗口点→视图设备像素只有 `App::windowPointToViewPixels` 一份实现，UI 派发与
`world.screenToWorld` 共用；`CameraComponent` 提供取景范围内的 `viewSize` / `viewAspect` /
`screenToWorld` / `worldToScreen` 真方法。

# D6 上层不感知虚拟文件系统；路径是类型

状态：accepted（2026-11-15，第五版）。相关：[D4](D4-mount-table-and-spelling.md)、[D5](D5-extension-points.md)、[D7](D7-script-assets-and-sidecars.md)、[D8](D8-lua-script-assets-deferred.md)。

## 问题

连续几版都在让“路径怎么表示”漏到上层：脚本前缀写死、`scriptRoots` 字段、Lua 里写 `require("Project://…")`、C++ 里拼 `"Engine://Content/Lua"`。VFS 是引擎底层的文件访问实现，“虚拟”是它的内部形态，不该成为上层词汇。

Lua 的模块解析又试过“名字空间”（`ya.*` / `project.*`），结果模块名里带上了 `Content`——那是路径换了分隔符，业务不该知道内容目录叫什么。

## 决定

### A. 分层：虚拟形态不外泄

- VFS 只在 CORE 内部；直接使用它的只有持有文件 IO 的层：资源加载、脚本加载、shader 输入、编辑器文件操作、工具的命令行边界；
- 上层（WORLD/RENDER/GUI/编辑器 UI）引用资产只用 `AssetId`/`AssetRef<T>`；上层代码不出现 `Mount://` 拼写，也不出现 VFS 类型。

### B. 路径是类型

- `FPath` 是值类型（挂载 + 相对路径），构造即校验；命名根 `FPaths::ProjectDir/ProjectContentDir/EngineDir/EngineContentDir` 是唯一知道挂载名的地方；
- `parse`/`toString` 只用于边界（JSON、CLI、日志）；VFS 的 IO 收 `FPath`。

### C. Lua 模块解析用原生 `package.path`

- 宿主在 Lua 初始化时用 `FPaths` 取引擎 Lua 目录与项目 `Scripts` 目录，经 `translatePath` 变成宿主路径后**追加**到 `package.path`；不覆盖用户已有条目，不出现 `://`；
- 业务脚本只写 `require("Quests")`，不感知 contentDir；解析完全由 Lua 原生 searcher 完成；
- 名字空间注册表方案已弃；脚本内的资产引用暂用 `AssetPath.Project/Engine`（3 处），归宿见 [D8](D8-lua-script-assets-deferred.md)。

## 判据

- 上层源与头文件里 grep `VirtualFileSystem` 与 `://` 为 0（CORE 实现与边界解析除外）；
- C++ 里 `"Mount://…"` 字面量为 0（测试构造外部输入除外）；
- Lua 源码 `://` 为 0，且 `package.path` 原有的相邻条目仍然存在；
- `contentDir` 改名 `Assets` 后 `./ya run` 与 `./ya asset check` 照常，`require` 仍成立，框架代码零改动。

## 后果

删：`scriptRoots`、`LuaModuleSearch` 的注册表与 searcher、`game::mounts::*`、`App.cpp` 的 `GameRoot` 别名挂载、`FileExplorer` 按名排序、`hasContentComponent` 与 `filename()=="Content"`、`ya_cli` 的 `ASSET_CHECK_ROOTS`、`AssetInspect --content-root` 的 `"Content"` 缺省。

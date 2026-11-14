# D4 挂载表属于 VFS，拼写解析与规范化只在 VFS 一处

状态：accepted（2026-11-14，合并原「声明拼写」与「引擎内容挂载」两份）。相关：[契约 §6.1/§6.3](../contracts.md)、[D2](D2-registry-index-boundary.md)、[D3](D3-command-host-and-write-authority.md)。

## 问题

路径翻译本来就在 `VirtualFileSystem`：它持有挂载、把拼写变成盘上文件。可是拼写的另一半天天在各层重复实现：扫描器按「扫描根的最后一段就是挂载名」猜前缀，工具自己维护一份有序挂载表，编辑器把物理路径转回拼写时又写了一份最长前缀匹配。

结果是同一份资产有几套口径：工具里能解析、游戏里解析不到；`Mount:/x` 被不同层分别擦掉斜杠；反向构造出来的 `Mount:x` 新语法自己都读不了。挂载这件事没有权威，只有补丁。

## 决定

**挂载表就是 VFS 的 map，拼写的读与写都是 VFS 的方法。** 不再有 `ContentMounts` 这样的第二份表类型。

- `FMountPoint{ root, order, readOnly }` 是每条挂载的全部事实。`order` 不是嵌套：`ProjectContent`(0) 在 `Project`(1) 里面，`Engine`(2) 是另一棵树；它同时决定「同长根谁更规范」与扫描顺序。
- `mount(name, root, order, readOnly)` 是唯一注册入口；`mountProjectRoots(vfs, projectRoot, engineRoot = {})` 是项目那一层的唯一调用点，注册 `Project://`、`ProjectContent://`、`Engine://` 并返回扫描根。内容根已经在引擎树里时只注册一个：判断留在这个函数里，不外泄成规则。
- 拼写只有一种：`<mount>://<relative>`。`Mount:/x`、`Mount:x` 是 `MalformedSpelling`（error），消息给正确写法；没有挂载名是 `MissingMount`（error），没有默认挂载可退。
- 解析与规范化都在 `VirtualFileSystem::resolveSpelling`：一次查表得到 `{mount, relative, canonical}`，**规范拼写 = 根最长的挂载，同长用 `order` 小的**。所以 `Project://Content/x` 读进来就是 `ProjectContent://x`；索引、边、诊断、打包器只存这一种。
- 反向构造同一张表：`toVfsPath` 产出 `Mount://rel`，与 `translatePath` 构成往返。
- 消费者向 VFS 要答案，不自己拼：`AssetRegistry` 用 `resolveSpelling`/`toVfsPath`，`AssetOperations` 用 `mountProjectRoots`，`AssetRef` 用 `getMountPoint`。
- 删掉：`FContentMount` 与有序表、`contentMountsFor`、根末段启发式、`EngineContent`/`Game:Content` 特判、各层自己的最长前缀匹配。

## 为什么不是「资源层再包一层挂载表」

路径翻译已经在 VFS，第二份表只能靠调用方同步；同步就有先后，有先后就有一段时间两份真相。把表放进 VFS 之后，「拼写 → 文件」「文件 → 拼写」「拼写 → 规范拼写」是同一个对象的三个方法，没有第三处可以漂移。

## 后果

- 新增挂载 = 注册一行；运行时与工具走同一函数，`./ya asset check` 与游戏里看到的是同一套解析。
- 拼写错误的代价前移：写错在 `check` 与运行时之前报错并给出正确写法，不再静默落到工作目录的相对路径上。
- 只读挂载（`Engine://`、插件、submodule）带 `readOnly`：写入侧车必须落到项目存储，不能就地写。身份与元数据的完整模型见 D6（元数据存储）。
- 打包器（P2）复用同一解析：把闭包里的 `Engine://` 内容随包带上并重写拼写。
- 非资产路径（`scriptPath`、bench 的 `scene`）此轮仍是裸路径，与内容迁移同一笔收敛。

## 原子迁移：没有向前兼容

这条线没有发布版本，所以拼写迁移只能一次做完：同一次提交里，VFS 的挂载表、所有生成拼写的生产者（`canonicalizeAssetPath`、导入器的挂载判定）、全部内容与脚本数据（`Example/**`、`Engine/Content/**`）与测试断言一起切换。

- 旧的 `Engine:`/`Content:`/`Game:` 分支不是「改写成新前缀」，而是删掉：保留读旧格式的代码等于为不存在的用户维护第二份真相。
- 也不能拆成「先改读方、再改数据」两笔：中间态旧数据读不了、新数据还没写，任何一笔单独存在都只能是红的。
- 判据是 `./ya asset check` 每个内容根 0 error，加上反查：`Example/**/Content/**`、`Engine/Content/**`、`Engine/Source/**` 里 `"Content:`、`"Engine:/`、`Engine/Content/` 命中 0。
- 真实运行要能看到新拼写：`./ya control start --project <X> --exit-after-frame 60` 退出 0，日志里加载的是 `Engine://Content/...` 或 `ProjectContent://...`。

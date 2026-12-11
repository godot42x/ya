# D3 命令面的宿主与内容写入权威

状态：accepted（2026-11-14）。相关：[契约 §6.3](../contracts.md)、[计划 P1](../plan.md)。

## 问题

`./ya asset where/check/mv/rm` 需要一个宿主；而 mv/rm 改的是盘上内容，引擎可能正开着同一份内容（编辑器持有内存注册表、已打开文档、按路径做键的 AssetManager 槽）。外部写入不会让它报错，只会让它静默过期，并在下次保存时写回旧路径。

## 决定

- 实现只有一处：Resource/Core 的同一个操作对象，编辑器（P8）与工具都调用它；宿主只做参数转发，不复制逻辑。
- 宿主沿用目标线既有约定：`Engine/Programs/AssetInspect`（target `ya-asset`，cxxopts，链 `ya-engine`），`./ya asset` 是唯一人类入口；本线只把动词表换成 where/check/mv/rm（旧 inspect/explain/cook/verify 属 D1 已废的 Cook 链，不回填）。
- 写权威按项目实例判定：写命令先探 `<projectPath>|editor` 与 `<projectPath>|game` 的 ProcessLock，并用 readInstanceRecord 取持有者 pid/controlPort。有活实例 → 拒绝，报出持有者并要求“关闭它或从编辑器做”；无活实例 → 离线执行。把操作转发给活实例留 P8。
- 锁粒度以内容根为单位，只在一次写操作期间持有。内容根同时是将来 watcher 的界限（一个内容根 = 一个 watch = 一把锁），不为锁另造一套身份。
- 引擎只写项目内容根；`Engine/Content` 是发行内容，只由离线工具改，并要求“无任何活实例”。今天实例记录只能按键查，完整回答需要补 listInstanceRecords。
- 读命令（where/check）不取锁；检测到活实例时报告“快照可能与其内存状态不一致”，不拒绝、不降级为部分结果。

## 为什么不靠 watcher 兜

现有 `Core/System/FileWatcher` 是 mtime 轮询、监视建立时按目录扫描出的文件快照（新建文件看不见，只出 Modified/Deleted），只能每 tick 对已有文件 stat；真正按内容根的 OS watcher（FSEvents / ReadDirectoryChangesW / inotify，wasm 无）尚未实现，且契约 §8 已把“watcher 自动重导入”列为范围外。因此 P1 的安全性不能建立在“引擎会察觉外部写入”上：有活实例就拒绝写，是唯一不依赖检测的规则。

## 替代方案（否）

- 引擎整个生命周期独占它挂载的内容根：最简单，但等于禁止两个实例共享 Engine/Content，与“两个项目同时开”冲突。
- 工具始终独占写、取消编辑器自己的移动/删除：与 §6.3 冲突（编辑器也要做这两件事）。

## 影响

P1 第 5 笔实现该对象与命令面；契约 §6.3 增加写入权威一条；P8 复用同一对象并实现转发；将来若实现 watcher，只放宽读侧（实时刷新），不取消写权威。

# D5 扩展点：类型自述，注册器一次收集

状态：accepted（2026-11-14）。相关：[契约 §6.1](../contracts.md)、[D2](D2-registry-index-boundary.md)、[D4](D4-mount-table-and-spelling.md)。

## 问题

「有哪些资产类型」「哪些组件带引用」这两份知识没有主人，被写在调用方：

- `Core/AssetRef.cpp` 手列 `BuiltinAssetTypeRegistration`：facet 与 `AssetTypeDesc`（名字、显示名、扩展名、资源类型）逐类写一遍；
- `IAssetRefResolver` 每类一个 `acquireX` 纯虚方法；`MeshRef` 根本没有可 acquire 的东西却仍占清单一位；
- 每个 ref 类型的 `getResolveState()` 是同一段 switch 的三份拷贝；
- `.scene.json` producer 手写 `collectLuaScriptPaths` 读 `LuaScriptComponent.scripts[].scriptPath`（该组件手写序列化）；下一个手写组件再写一段。

新增一种资产类型或一个手写组件，要改的是调用方，不是类型自己。扩展点长在 Core 里，每加一项都要开一次刀。

## 决定

谁拥有数据，谁声明；注册器只做一次遍历。不新建注册框架，也不保留旧的 `acquireX` 兼容层。

- 资产类型：每个 ref 类型带 `assetTypeDesc()`（名字、显示名、扩展名、资源类型）。扩展名是资源层事实，不留在 `Core/AssetRef.cpp`。
- 注册：`ClassRegistry` 补 `forEachClass`，遍历 `isDerivedFrom(AssetRefBase)` 的类，逐个 `registerAssetRefJsonFacet` 与 `AssetTypeRegistry::registerType`；跟随 `ClassRegistry` 版本变化重新收集，插件后注册的类型同样进来。
- 加载：`IAssetRefResolver::acquire(type_index_t refType, const AssetId&)` 返回非模板 slot 基类（带 `state`）；`AssetRef<T>::rebind()` 与 `getResolveState()` 各一份模板实现，类型差异留在类型里（`MeshRef` 覆写为 no-op）。
- 组件引用：手写序列化的组件在序列化处提供 `collectDeclarations(json, sink)`；`.scene.json` producer 按组件名分发，不新增分支。

## 判据

- 在测试里新增一个 ref 类型、不改 Core 任何文件，它能被注册、序列化、解析；
- producer 侧新增一个手写序列化且带引用的组件、不改 producer，边数正确；
- 线格式、注册表与边语义不变，A/B 的验收原样复验。

## 后果

- 删除：`BuiltinAssetTypeRegistration` 手列清单、`IAssetRefResolver::acquireTexture/acquireModel`、三份 `getResolveState`、`collectLuaScriptPaths` 特判。
- 保留：`AssetTypeDesc` 仍是登记数据的形状，只是它的值从类型来。
- 顺序：先于 `mv`/`rm`——命令要按类型拿扩展名，先让类型数据有主人，写路径就不用改第二遍。

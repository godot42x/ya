# D2 身份注册表与依赖索引的边界

状态：accepted（2026-11-13）。相关：[契约 §5/§6.1](../contracts.md)、[计划 P1](../plan.md)。

## 问题

资源层要同时回答两类问题：“这个 uuid 是什么、在哪、什么 kind、扫描有无问题”（身份），与“谁依赖谁、根集合闭包是什么”（依赖）。两件事都需一份权威，合在一个类里会混淆，各存一半又会漂移。废弃范围 3c9ebf5..935d065 已实现过依赖图（AssetIndex），但用的是 D26 之前的路径身份。

## 决定

- AssetRegistry 只做身份与扫描：uuid→记录、path→uuid；记录 type/sourcePath/hasSource/hasSidecar；出 §6.1 诊断；不存任何依赖边。
- AssetIndex 只做依赖图：前向边由各格式 producer 声明，反向边在 Index 内派生；提供 dependenciesOf / referencersOf / closureOf / unreferencedAssets；不存 kind、路径映射或内容。
- Index 建在 Registry 之上：节点键为 AssetId（资产）或非资产路径；路径引用转 uuid 节点、保存时刷新 hint 都走 Registry。
- 二者各自单一权威，不互相复制同一事实。

## 与废弃方案的差异

复用 AssetIndex 的 API 与测试思路（重扫替换边、删 owner 双向清边、闭包环安全排序、子资产边跟随文档 owner、unreferenced 作打包根诊断）。差异：① 键从 AssetAddress 路径改为 AssetId / 非资产路径；② producer 走 ProducerDeclaration 后缀注册表，不按后缀猜引用；③ 废弃树里 AssetDependencyScanner 在 Core/Common 与 Resource/Core 各一份，本线只在 Resource/Core 保留一处。

## 影响

P1 第 3 步实现 AssetIndex；AssetRegistry 已作为其底座。code-index 里指向不存在 AssetDependencyScanner.h 的过期行随之清理。

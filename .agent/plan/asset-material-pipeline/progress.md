# 进度

## 2026-11-13

- 建立本线：契约、计划、决定、README、当前状态落盘，main 提交。
- 核对 main（0ce3c4350）基线：有 UUID(64位)/VFS/ProcessLock/AssetManager/AssetTypeRegistry/AssetSlot/路径 AssetRef/简单 AssetMeta/运行时材质组件/package；缺 128 位 AssetId、严格 JSON、原子写、AssetRegistry、UUID 引用、Derived、导入器、asset 命令、预制体、glTF。
- P1 开工第一笔：Core 新增 128 位 AssetId（RFC 4122 v4，严格 parse/format/hash）+ 单测；严格 JSON 直接复用 cbf3572b9 的 JsonDocument，不重造。

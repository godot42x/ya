# 进度

## 2026-11-13

- 建立本线：契约、计划、决定、README、当前状态落盘，main 提交。
- 核对 main（0ce3c4350）基线：有 UUID(64位)/VFS/ProcessLock/AssetManager/AssetTypeRegistry/AssetSlot/路径 AssetRef/简单 AssetMeta/运行时材质组件/package；缺 128 位 AssetId、严格 JSON、原子写、AssetRegistry、UUID 引用、Derived、导入器、asset 命令、预制体、glTF。
- P1 开工第一笔：Core 新增 128 位 AssetId（RFC 4122 v4，严格 parse/format/hash）+ 单测；严格 JSON 直接复用 cbf3572b9 的 JsonDocument，不重造。
- P1 第二笔：Core/Os/File 原子读写（同目录临时文件+回读校验+rename 发布，Windows MoveFileEx），InstanceRegistry 改用它消除重复；FileAtomicsTest 与 AssetId 回归 9/9 通过。
- P1 第三笔：AssetMeta 升级为 owner-schema（type/version/uuid/settings/subassets/retired/remap，settings 不透明），严格 JSON（重复键/未知字段/版本/uuid 校验）与原子保存；AssetMetaFormatTest 4 例 + 闭包/AssetId/File 共 14/14 通过。
- P1 第四笔：Resource/Core 新增 ya::AssetRegistry（扫描内容根侧车，建 uuid→记录与 path→uuid 两表，出 DuplicateUuid / InvalidSidecar / SidecarWithoutSource 诊断，扫描不写文件）；原 GameEditor 里误名且无人使用的工厂表改名 AssetFactoryRegistry 让出类型名，不新增嵌套命名空间。AssetRegistryTest 4 例 + 回归 18/18 通过。

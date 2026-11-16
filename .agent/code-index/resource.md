# Resource 功能入口

[返回总入口](README.md)。公共 JSON 文档与排版、反射编解码与持久地址见 [Core 索引](core.md)，不在资产层另建同职能实现。

| 功能与职责 | 公共声明入口 | 实现入口 |
| --- | --- | --- |
| 资产管理与加载入口 | [AssetManager.h](../../Engine/Source/Framework/Resource/include/Resource/AssetManager.h) | [AssetManager.cpp](../../Engine/Source/Framework/Resource/AssetManager.cpp) |
| 资产路径拼写：盘路径→`Mount://rel`、规范拼写只经挂载表 | [AssetRef.h](../../Engine/Source/Framework/Core/include/Core/Common/AssetRef.h) | [AssetRef.cpp](../../Engine/Source/Framework/Core/Common/AssetRef.cpp) |
| 纹理导入设置 | [AssetManagerTypes.h](../../Engine/Source/Framework/Resource/include/Resource/AssetManagerTypes.h) | [AssetTextureManager.cpp](../../Engine/Source/Framework/Resource/Manager/AssetTextureManager.cpp) |
| 资产侧车 owner-schema（type/version/uuid/settings/subassets/retired/remap，严格 JSON + 原子写）；外部 override 的 `basedOn`/`overrides` 与稳定摘要 | [AssetMeta.h](../../Engine/Source/Framework/Resource/Core/include/Resource/Core/Meta/AssetMeta.h) | [AssetMeta.cpp](../../Engine/Source/Framework/Resource/Core/Meta/AssetMeta.cpp) |
| 资产注册表：内容根 + 项目 `.ya-meta/<Mount>/<rel>.ya-meta.json` 扫描、外部身份/override 合并、uuid↔path 两表与诊断；打包模式只读 `Assets/manifest.json`，不扫盘 | [AssetRegistry.h](../../Engine/Source/Framework/Resource/Core/include/Resource/Core/Meta/AssetRegistry.h) | [AssetRegistry.cpp](../../Engine/Source/Framework/Resource/Core/Meta/AssetRegistry.cpp)、[AssetRegistryManifest.cpp](../../Engine/Source/Framework/Resource/Core/Meta/AssetRegistryManifest.cpp) |
| 包闭包与资产类型打包策略：根集合、`AssetIndex::closureOf`、uuid/kind/format/sourcePath/canonicalSpelling、非资产路径、失败文件名 | —（命令行 `ya-deps`） | [main.cpp](../../Engine/Programs/AssetDeps/Source/main.cpp) |
| 只读检查/查询与资产写入（check、where、mv、rm；宿主无关的写权威与引用报告） | [AssetOperations.h](../../Engine/Source/Framework/Resource/Core/include/Resource/Core/Tooling/AssetOperations.h) | [AssetOperations.cpp](../../Engine/Source/Framework/Resource/Core/Tooling/AssetOperations.cpp) |
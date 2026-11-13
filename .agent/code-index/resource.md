# Resource 功能入口

[返回总入口](README.md)。公共 JSON 文档与排版、反射编解码与持久地址见 [Core 索引](core.md)，不在资产层另建同职能实现。

| 功能与职责 | 公共声明入口 | 实现入口 |
| --- | --- | --- |
| 资产管理与加载入口 | [AssetManager.h](../../Engine/Source/Framework/Resource/include/Resource/AssetManager.h) | [AssetManager.cpp](../../Engine/Source/Framework/Resource/AssetManager.cpp) |
| 纹理导入设置与 sidecar 编解码 | [TextureImportSettings.h](../../Engine/Source/Framework/Resource/Core/include/Resource/Core/TextureImportSettings.h) | [TextureImportSettings.cpp](../../Engine/Source/Framework/Resource/Core/TextureImportSettings.cpp) |
| 资产侧车 owner-schema（type/version/uuid/settings/subassets/retired/remap，严格 JSON + 原子写）与默认配置 | [AssetMeta.h](../../Engine/Source/Framework/Resource/Core/include/Resource/Core/Meta/AssetMeta.h) | [AssetMeta.cpp](../../Engine/Source/Framework/Resource/Core/Meta/AssetMeta.cpp) |
| 内容根资产注册表（侧车扫描、uuid↔path 两表、扫描诊断） | [AssetRegistry.h](../../Engine/Source/Framework/Resource/Core/include/Resource/Core/Meta/AssetRegistry.h) | [AssetRegistry.cpp](../../Engine/Source/Framework/Resource/Core/Meta/AssetRegistry.cpp) |
| 依赖边、扫描根与资产依赖扫描 | [AssetDependencyScanner.h](../../Engine/Source/Framework/Resource/Core/include/Resource/Core/AssetDependencyScanner.h) | [AssetDependencyScanner.cpp](../../Engine/Source/Framework/Resource/Core/AssetDependencyScanner.cpp) |

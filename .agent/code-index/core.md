# Core 功能入口

[返回总入口](README.md)。下列能力属于 Core，业务模块直接引用公共入口；接口和行为以源码为准。

| 功能与职责 | 公共声明入口 | 实现入口 |
| --- | --- | --- |
| JSON 文档解析、重复键拒绝与文档外壳编解码 | [JsonDocument.h](../../Engine/Source/Framework/Core/0_include/Core/Common/JsonDocument.h) | [JsonDocument.cpp](../../Engine/Source/Framework/Core/Common/JsonDocument.cpp) |
| JSON 文本排版与叶子数组格式 | [JsonFormat.h](../../Engine/Source/Framework/Core/0_include/Core/Common/JsonFormat.h) | [JsonFormat.cpp](../../Engine/Source/Framework/Core/Common/JsonFormat.cpp) |
| 反射字段 JSON 编解码：标量、枚举（名或整数、大小写不敏感）、类、容器、optional | [ReflectionSerializer.h](../../Engine/Source/Framework/Core/0_include/Core/Reflection/ReflectionSerializer.h)、[OptionalProperty.h](../../Engine/Source/Framework/Core/0_include/Core/Reflection/OptionalProperty.h) | [ReflectionSerializer.cpp](../../Engine/Source/Framework/Core/Reflection/ReflectionSerializer.cpp) |
| 反射枚举名字：enumText 从注册表取名字，tryEnumFromText 大小写不敏感解析；自动化/配置/编辑器共用一份拼写 | [EnumText.h](../../Engine/Source/Framework/Core/0_include/Core/Reflection/EnumText.h) | 同左 |
| 反射值复制 | [ReflectionCopier.h](../../Engine/Source/Framework/Core/0_include/Core/Reflection/ReflectionCopier.h) | [ReflectionCopier.cpp](../../Engine/Source/Framework/Core/Reflection/ReflectionCopier.cpp) |
| Core 原子文件读写：临时文件+回读校验+rename 发布 | [File.h](../../Engine/Source/Framework/Core/0_include/Core/Os/File.h) | [File.cpp](../../Engine/Source/Framework/Core/Os/File.cpp) |
| Core SHA-256：字节与文件摘要、sha256:<hex> 拼写、64 位小写校验 | [Sha256.h](../../Engine/Source/Framework/Core/0_include/Core/Common/Sha256.h) | [Sha256.cpp](../../Engine/Source/Framework/Core/Common/Sha256.cpp) |
| 128 位资产身份（RFC 4122 v4）：生成、严格解析、格式化、比较、hash | [AssetId.h](../../Engine/Source/Framework/Core/0_include/Core/Common/AssetId.h) | [AssetId.cpp](../../Engine/Source/Framework/Core/Common/AssetId.cpp) |
| 挂载表与路径拼写：`<mount>://rel` 三态解析、规范拼写（最深根，同长按 order）、物理路径反拼写、项目三挂载注册；打包模式拒绝包外路径并记录 | [VirtualFileSystem.h](../../Engine/Source/Framework/Core/0_include/Core/System/VirtualFileSystem.h) | [VirtualFileSystem.cpp](../../Engine/Source/Framework/Core/System/VirtualFileSystem.cpp) |
| 运行时本地化：每语言表、回退链、语言切换事件、`{N}` 替换与缺键诊断 | [LocalizationManager.h](../../Engine/Source/Framework/Core/0_include/Core/Localization/LocalizationManager.h) | [LocalizationManager.cpp](../../Engine/Source/Framework/Core/Localization/LocalizationManager.cpp) |
| 启动挂载根：打包运行时以可执行文件目录为包根（macOS/Linux/Windows），开发态沿用 cwd | [GameRuntimeBootstrap.h](../../Engine/Source/Applications/GameRuntime/0_include/GameRuntime/Bootstrap/GameRuntimeBootstrap.h) | [GameRuntimeBootstrap.cpp](../../Engine/Source/Applications/GameRuntime/Bootstrap/GameRuntimeBootstrap.cpp) |
| 类型化挂载路径：`FPath` 的 mount+relative 不变量、`FPaths` 根入口 | [Path.h](../../Engine/Source/Framework/Core/0_include/Core/System/Path.h) | [Path.cpp](../../Engine/Source/Framework/Core/System/Path.cpp) |
| 运行实例登记与活实例探活：claim key、发布记录、遍历记录 | [InstanceRegistry.h](../../Engine/Source/Framework/Core/0_include/Core/Os/InstanceRegistry.h) | [InstanceRegistry.cpp](../../Engine/Source/Framework/Core/Os/InstanceRegistry.cpp) |
| 资产身份与引用 | [AssetId.h](../../Engine/Source/Framework/Core/0_include/Core/Common/AssetId.h)、[AssetRef.h](../../Engine/Source/Framework/Core/0_include/Core/Common/AssetRef.h)、[AssetRefTemplate.h](../../Engine/Source/Framework/Core/0_include/Core/Common/AssetRefTemplate.h) | — |
| 文档资产的类型化持久引用 | [AssetRefTemplate.h](../../Engine/Source/Framework/Core/0_include/Core/Common/AssetRefTemplate.h) | 模板实现位于公共头 |
| 栈回溯：调用栈捕获（名字+偏移）、断言栈打印、致命信号处理器；execinfo/std/boost/noop 四模型在构建期选一个 | [StackTrace.h](../../Engine/Source/Framework/Core/0_include/Core/StackTrace.h) | [StackTrace.Execinfo.cpp](../../Engine/Source/Framework/Core/StackTrace.Execinfo.cpp)、[FatalSignalHandler.cpp](../../Engine/Source/Framework/Core/FatalSignalHandler.cpp) |
| 日志签名统计：每行按签名折叠计数（数字/指针/长地址归一）、记录 level 与来源、首末帧，判 tick 内刷屏；进程退出写旁路文件，供 lint 与 RPC 读取 | [LogCensus.h](../../Engine/Source/Framework/Core/0_include/Core/LogCensus.h) | [LogCensus.cpp](../../Engine/Source/Framework/Core/LogCensus.cpp) |
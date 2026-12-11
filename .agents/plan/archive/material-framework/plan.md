# 材质与资产框架全面重构计划

状态：用户已确认以共同祖先建立 `new-main`；P0 历史恢复与配置审计已开始，P1–P7 尚未完成。本文件记录架构评估、资产管线依赖、typed AssetRef、checkpoint、历史策略和自我修正协议。稳定契约见 [contracts.md](./contracts.md)，实际进度见 [progress.md](./progress.md)，能力状态见 [feature_matrix.json](./feature_matrix.json)，设计变更见 [decision-log.md](./decision-log.md)，恢复规则见 [history-replay-policy.md](./history-replay-policy.md)。

## 基线与范围

本轮架构核对曾以 `64b4db13166c11540a95a8f3647035025a9a870b` 为源码参考；新线实际起点已经确定为 `039570590228cb9f3df35fc00e6334e67c5d77e7`。从该共同祖先建立 `new-main`，只筛选恢复非资产/材质能力；资产、材质、Resource/AssetRef、导入/依赖/打包相关提交进入就地重构。共享 checkout 的 MaterialComponent 指针转换、GBuffer 和 MaterialDescPool 未提交改动仍不属于本线产物，也不会被纳入 new-main。

历史恢复阶段不直接搬运旧材质/资产实现；材质和资产代码会在 new-main 按本计划的权威模型重构。生命周期问题见[上一轮评审](<../../review/material-system-2026-11-09.md>)；实现仍必须以本计划的架构契约和可测 checkpoint 为准。

方向优先级：上一轮报告的修复排序不是实施计划。后续若启动重构，应先明确资产/实例权威与发布边界，再决定局部缺陷的修法；共享发布类问题不再以新增状态判据作为默认方向。

## 总计划说明

本文件由单次架构评估升级为跨 session 的全面重构计划。旧的源码判断保留在后文；本计划新增的分区、依赖、checkpoint 与修正规则优先于旧的局部修复排序。

## 计划级结论

这条线应按“资产引用/作者文档 → 材质作者模型 → 运行时解析 → 渲染扩展 → 历史收口”做完整重构计划；不把材质当成只改 Render3D 的局部项目。与[资产框架完整迁移计划](../asset-pipeline/plan.md)是父子关系：资产线拥有逻辑地址、引用、文档 schema、导入/重导入、依赖图、lock、包 manifest 与编辑器资产操作；本线拥有材质作者 schema、实例覆盖、材质解析、technique 和 GPU 发布。两线共享契约，但不共享一份“材质状态表”。

计划必须允许在实现中修正设计。稳定的是不变量、所有权和验收能力；类型命名、文件布局、具体 registry 形状和迁移顺序可以根据证据改变。修正必须进入决策记录和进度，不通过偷偷保留第二套路径来吸收冲突。

## 与资产管线的依赖

| 资产管线能力 | 材质重构消费 | 依赖关系 |
| --- | --- | --- |
| C0/C1 类型注册、反射 schema、typed dependency scan | MaterialRef、材质文档引用和纹理依赖 | 前置；不能用材质专用字符串表替代 |
| C2 构建键、lock、staging、结果发布 | MaterialAsset 及其派生 payload | 前置；runtime cache 不得成为资产引用目标 |
| C3/C4 模型文档、Material 子资产、普通实例化 | 导入材质物化、材质槽与实例组件 | 共同闭环；模型系统不能另建 shared runtime material |
| C5 编辑器能力与文档会话 | 资产编辑、实例 override、Inspector 继承显示 | 共享事务与 schema，面板可由材质线提供 |
| C6 改名/移动/删除事务与反向依赖 | MaterialRef、模型材质子项和覆盖的安全更新 | 前置；不能只更新路径文本 |
| C7 全资产域打包与产品配置 | 材质、纹理、shader/technique 的运行闭包 | 资产线负责闭包，材质线声明 runtime_required |
| C8 Vulkan/GL/WebGL2 和 Windows 证据 | 材质实际出帧、资源生命周期和跨端一致性 | 共同收口；GPU 变更必须真实启动 |

资产线当前已把 Material 列为 C3/C7/M13 的资产域，但没有定义材质 authoring/resolve/technique 的内部契约；因此不应把整个材质设计重复写进资产线，也不能让材质线另造一套 AssetRef、AssetIndex 或打包规则。

## AssetReference 与独立资产引用类型

Meta::AssetReference 是反射元数据键，只表示“这个字段是一个资产路径字符串”。它适合必须有意保存裸字符串的普通路径字段，但它不是资产引用的运行时或作者态类型。旧 tip 的扫描器先检查 isAssetRefType(property.typeIndex)，再检查 .assetReference()，说明两条语义可以分开；共同祖先/new-main 尚未恢复该扫描器，不能当作当前实现。

目标规则如下：

1. 新增持久资产关系一律使用独立的值类型：AssetAddress（逻辑路径＋可选子资产键）和按资产域定义的 AssetRef<T>/MaterialRef/TextureRef 等。作者值只保存逻辑地址；运行时 AssetHandle<T>、generation 和 observer 属于解析记录或资源层。
2. 依赖扫描、序列化、Inspector、拖放兼容性和打包闭包从 typed reference 的类型能力获得资产类型，不要求持有该引用的每个组件再写 .assetReference()。
3. 添加一种新的资产类型时，需要在该类型自己的模块声明稳定 typeId、Ref/codec、provider 和 editor/runtime 能力；已有持有者、扫描器、通用资源服务和 RHI 不增加类型分支。这是开闭边界，不承诺新增类型完全零声明。
4. .assetReference() 只保留给有意保持普通字符串语义的例外字段；清单逐字段标记理由，不为旧资产格式保留兼容读法。它不能继续承载 MaterialRef、TextureRef 这类已知关系。
5. AssetRef<T> 的反射注册必须由引用类型自身完成，持有者只声明字段类型。序列化编码统一为逻辑 path 与可选 subasset；不得把 type_index、指针、slot 或宿主绝对路径落盘。

这会比“给每个字段加一个元数据标志”更接近 UE 式的独立引用表示，同时保留当前反射系统对裸路径字段的显式声明能力。具体是否用模板、显式包装类型或生成注册代码，属于 P1 的实现选择；不应在 P1 前把它扩散到材质和模型迁移。

## 全量重构的工作分区

| 工作区 | 目标 | 完成后的旧东西 |
| --- | --- | --- |
| P0 基线与切线 | 固定源码/资产/历史基线，冻结旧路径清单和验收夹具 | 不改代码，不让新的局部补丁进入旧架构 |
| P1 AssetRef 与反射 | typed address/ref、依赖扫描、序列化、Inspector/打包消费统一 | 裸字符串资产表只剩有理由的例外 |
| P2 材质资产与模型导入 | MaterialAsset、纹理/子资产引用、模型导入物化和 lock/依赖闭包 | 模型 runtime shared material cache |
| P3 统一作者实例 | MaterialInstanceComponent、显式稀疏 override、继承/Revert、prefab/scene 事务 | 三种专用材质组件的作者权威、副本回填 |
| P4 解析与资源发布 | 单一 resolve record，异步资源只造成失效，整体发布只读 ResolvedMaterial | adoption/provenance/publishedPaths、使用者向 definition 重发布 |
| P5 渲染扩展 | family capability/technique、公共 Slang 契约、forward/deferred 接入、按 flight GPU 存储 | 通用服务中的 PBR/Phong/Unlit 名单、重复参数桥接 |
| P6 编辑器与部署闭环 | Inspector、ContentBrowser、重导入、改名/移动、打包与真实应用 | 材质/模型各自专用编辑和发布旁路 |
| P7 删除与历史收口 | 删除旧组件、registry/cache/row 和未消费字段；整理新架构提交线 | 双架构并存与不可读的临时提交序列 |

P1–P2 属于资产管线强耦合区；P3–P5 是材质核心；P6–P7 是跨线收口。不能先在 P5 造出一个只适用于当前路径的通用材质 API，再倒逼资产线迁移。

## Checkpoint 与修正协议

每个 checkpoint 只交付一个可观察能力，并同时包含代码、验证和 progress 记录：

- M0：完成字段/引用/消费者 inventory，确定基线、旧路径删除条件和最小 fixtures。
- M1：typed AssetRef 进入反射、依赖图、文档、编辑器和打包；新增 typed ref 不改通用消费者。
- M2：PBR MaterialAsset 与模型材质子资产可导入、保存、加载、重建和打包；不创建 runtime definition 作为资产源。
- M3：PBR 实例覆盖在 scene/prefab/Inspector 中闭环，资产编辑、实例编辑和 Revert 影响范围正确。
- M4：PBR resolve 与异步纹理、Loading/Ready/Failed、forward/deferred、flight GPU 生命周期真实出帧。
- M5：Phong/Unlit 按同一 family 接口迁移并删除旧三组件共享链。
- M6：独立第四 family 验证扩展边界；通用 resource/linkage/serializer/RHI 不增加类型分支。
- M7：跨资产线 C8、两后端、示例和部署包收口；旧代码与旧 schema 删除。
- M8：新架构稳定后，核对新线的 checkpoint 闭合、无双权威和可读提交顺序；不再改写旧的 843 笔历史。

修正协议固定为：

1. 发现与当前契约冲突时，停止扩展当前 checkpoint，记录最小复现、影响面和证据。
2. 判断冲突属于实现错误、契约错误、依赖遗漏还是范围变化；不要用兼容分支混淆四者。
3. 若只改变实现，不改变所有权、数据语义和验收，则更新 checkpoint 说明后继续。
4. 若改变作者语义、持久格式、资产边界、跨端要求或历史策略，必须更新 contracts.md、feature_matrix.json 和 decision-log.md，重算受影响 checkpoint，并把旧选择标记为 superseded。
5. 若修正影响用户可见取舍，再向用户提交一个具体选择；否则由负责人按证据修正，不为每个内部命名变更停线。
6. 每个 checkpoint 重新验证已通过的上游能力；任何新失败都记录为回归或环境/产物问题，不能用“计划已变”掩盖。

## 提交历史策略

用户已明确选择共同祖先 `039570590228cb9f3df35fc00e6334e67c5d77e7`，并要求使用 `new-main` 全量开发完成后再替换 `main`。历史恢复和架构重构因此在同一条隔离线上执行：

1. 旧 tip 保留在 `refs/backup/material-rebuild-pre-rewind-20261109`；共享 `main` 和其未提交 WIP 不动。
2. 非资产/材质且有实际能力的提交按依赖顺序筛选，每批 5–10 笔后统一配置、构建和测试；允许在 new-main 内重排、合并和删除垃圾提交。
3. 纯文档、重复试错、无效占位以及已被后续提交完整替代的提交不进入新历史；计划文档必须随对应代码和验证进入同一 checkpoint。
4. 资产/材质、Resource/AssetRef、材质 shader、导入/依赖/打包相关提交不直接 cherry-pick；它们进入 P1–P7 就地重构和删除旧路径。混合提交先人工拆分，保留与新架构兼容的非相关能力。
5. 首个恢复提交是 `498dbfa392559780df92ff6b83b875e3b8a6f718`，其旧入口替换冲突已在 new-main 解决；linked submodule 修复后 `./ya cfg` exit 0。完整清单和规则见 `history-replay-manifest.json`、`history-replay-policy.md`。
6. P0–P7、目标测试、真实应用启动和跨平台门禁全部通过后，才以 `git update-ref refs/heads/main <new-main-tip> <old-main-tip>` 做旧值 CAS 替换；失败时只修 new-main，不污染 main。

历史重建的语义是从共同祖先重新组织一条可读、可验证的提交线，而不是把 843 笔旧历史无筛选地复制回来。

## 计划工件

本目录按长线能力计划维护：

- plan.md：不变量、依赖、checkpoint、删除条件和变更协议。
- contracts.md：稳定作者/资产/运行时/渲染契约；若与资产线冲突，以双方 decision log 处理，不复制资产系统定义。
- feature_matrix.json：每项能力的状态与证据引用。
- progress.md：只记录真实代码、命令、输出和偏离；未运行不写 verified。
- decision-log.md：被 supersede 的设计选择、证据和影响；不作为第二份进度表。

用户已确认共同祖先与 new-main 筛选恢复策略，历史重建已开工；P1–P7 仍未开始。

## 结论

底层的参数块、纹理绑定、surface、版本消费和 RHI 分层值得保留；上层目前是三种固定材质的专用实现，加上尚未闭环的 definition/instance 设计。它不能算已经满足开闭原则和单一事实源的材质框架。

主要复杂度来自同时维持多种权威关系，而非 PBR/Phong/Unlit 本身：

1. owned 路径：Component 作者态 → runtime Material → GPU，方向基本清楚。
2. 模型 shared 路径：MaterialData → 组件与共享 Material；adopt 又从 runtime Material 回填组件，各组件还承担共享 Material 的纹理重发布。
3. definition registry 路径：factory 用 runtime Material 作 prototype，组件靠来源 generation、加载标记和 adoption 版本判断是否有权共享。
4. override row：身份句柄与分配器存在，但实际覆盖数据及渲染消费尚未闭环。

其中 2/3 是两套共享入口，4 尚未取代已有实例副本。共享资产、实例作者态、运行时缓存的边界还没有落成一种统一模型。

## 单一事实源：数据副本可以有，权威不能随路径改变

合理的缓存是单向、可丢弃、可重建、不可成为另一处作者入口。组件作者结构、Slang GPU 结构、GPU arena 不必强行合并为同一个物理对象；作者模型与设备布局也不必使用相同结构。

现状的问题是共享 Material 同时被当作 runtime cache 和 definition 真相：

- [MaterialComponent](<../../../Engine/Source/Framework/Render/Render3D/include/ECS/Component/Material/MaterialComponent.h>) 保存 authoring/resolved/adopt 三个版本、来源 generation 和加载信任标记。adoptDefinition 从 Material 回填作者数据，mayShareDefinition 还需按加载来源判断共享资格。
- [PBRMaterialComponent](<../../../Engine/Source/Framework/Render/Render3D/Component/Material/PBRMaterialComponent.cpp>) 的共享发布依赖使用者组件持有的纹理 handles；代码明确注明 definition 没有自己的 observer。shared resolve 又从每个使用者向 definition 刷新绑定。
- [Material](<../../../Engine/Source/Framework/Render/Render3D/include/Render3D/Material/Material.h>) 保存 definitionPublished 和 publishedSlotPaths，以限制多个使用者发布时谁能写什么。
- [ModelInstantiationSystem](<../../../Engine/Source/Framework/Render/Adapters/ModelInstantiationSystem.cpp>) 维护模型级 shared material cache；[MaterialFactory](<../../../Engine/Source/Framework/Render/Render3D/include/Render3D/Material/MaterialFactory.h>) 另有 definition registry。生产代码的 registerDefinition 调用目前只见于 GBuffer fallback，模型共享导入未统一进入它。

因此异步通知被当作作者编辑、导入 surface 漏发布等问题，虽有各自的局部错误，也暴露了状态所有者和发布入口分裂。仅加 guard 不能建立唯一权威。

还有一层是“定义是否单一”：

- [PBRForward](<../../../Engine/Shader/Slang/PBRForward.slang>) 与 [GBufferPass_PBR](<../../../Engine/Shader/Slang/DeferredRender/GBufferPass_PBR.slang>) 分别声明同构的 PBRParamsData。
- [PBRMaterial](<../../../Engine/Source/Framework/Render/Render3D/include/Render3D/Material/PBRMaterial.h>) 把 GBuffer 生成类型用作 runtime 参数类型。
- [ForwardLitPasses](<../../../Engine/Source/Framework/Render/Render3D/Common/ForwardLitPasses.cpp>) 再逐字段转换到 forward 生成类型。

Slang 生成 C++ 解决了各个接口的 CPU/GPU ABI 对齐，尚未解决同一材质参数跨 pass 的重复定义。相同语义与布局应由共享 Slang 契约定义；确有不同布局时，显式编码转换仍然合理，不应为追求一个结构而抹平差异。

## 开闭原则：必须按扩展维度判断

| 扩展维度 | 当前判断 | 证据与边界 |
| --- | --- | --- |
| 调整已有材质参数值、换已有纹理 | 局部支持 | typed edit 入口和 dirty queue 已有通用形状；shared 语义尚未闭环 |
| 新建已有 shading family 的材质资产 | 支持有限 | 可复用当前参数模型，definition 与导入 cache 还不是同一种资产路径 |
| 给 PBR 增加参数或槽位 | 改动分散 | 作者字段、slot enum/mapping、Slang 两份参数块、上传映射和导入映射需要对账；作者模型与 GPU 表示分离合理，重复同构定义不合理 |
| 增加一个兼容现有 pass 契约的 shading family | 不满足框架层开放扩展 | 至少模型导入、组件联动、资源调度、forward、GBuffer、deferred lighting 六个位置直接知道当前类型集合 |
| GPU 上传与 RHI 操作复用于材质类型 | 有通用基础 | MaterialDescPool 使用通用操作和回调；RHI 源码未检出三个具体材质类名 |
| 引入新 GBuffer 编码、光照算法或渲染阶段 | 属于渲染契约变化 | 本来就可能需要修改管线，不能承诺所有 BRDF 都只加一份声明 |

可核对的类型集合位置：

- [MaterialRenderLinkageRule](<../../../Engine/Source/Framework/Render/Adapters/Material/MaterialRenderLinkageRule.cpp>) 在识别、连接、断开和初始化中枚举材质组件。
- [GameplayResourceBinding](<../../../Engine/Source/Framework/Render/Render3D/Services/GameplayResourceBinding.cpp>) 在识别、初次扫描、编辑判定、slot 更新、resolve pump 和审计中重复枚举三类组件。
- [ForwardLitPasses](<../../../Engine/Source/Framework/Render/Render3D/include/Render3D/Common/ForwardLitPasses.h>) 直接持有各 family 的 frame 数据、layout、pipeline 和 pool。
- [GBufferStage](<../../../Engine/Source/Framework/Render/Render3D/include/Render3D/Deferred/GBufferStage.h>) 直接持有各 family 数据。
- [LightPass](<../../../Engine/Shader/Slang/DeferredRender/LightPass.slang>) 以固定 shadingModelID switch 分派 PBR、Phong、Unlit。

模板基类和工厂能创建一个新 C++ 类，并不代表它能自动进入资源、场景、渲染闭环。若产品只固定支持三类材质，有限 switch 有其成本优势；但当前也承担了 registry、provenance 和 row identity 的通用化成本，尚未换来扩展成本的下降。

## 复杂度取舍

保留：

- 作者模型、资源解析结果、GPU 表示的职责分离。
- Slang 生成 GPU 类型与 shader ABI；typed edit、整块参数提交。
- 通用 surface 语义、opaque/transparent 分类与 surface pipeline variants。
- 资源可用性通知、运行时内容 revision、每个 consumer 的 uploaded revision。这几种事实不同，不应为了少几个字段并成一个 dirty bool。
- forward shading 在两条 pipeline 之间复用的边界、通用 MaterialDescPool 与 RHI 隔离。

重构应消除或取代：

| 现有复杂度 | 根因 | 新模型应使什么变得多余 |
| --- | --- | --- |
| adoption 回填与序列化 provenance 推断 | 资产引用和实例作者数据没有明确表达 | 通过复制历史判断当前数据权威的常规分支 |
| published flag / slot path 写入许可 | 使用者组件帮助维护共享 definition | 每个使用者刷新 definition 的权限规则与防串写路径表 |
| 模型 shared cache 与 factory definition 两套入口 | runtime cache 承担资产身份 | 独立发布/采用顺序和两套共享决定 |
| 多服务中的材质类型名单 | 类型能力未在定义处统一声明 | resolver、linkage 等通用服务的具体材质分支 |
| 两份同构 Slang 参数块与跨 pass 拷贝 | 材质契约归属在 pass 内 | 共享字段的重复声明和同构逐字段桥接 |
| 无覆盖数据的 row identity | 先加身份，未交付实例语义 | 不能替代作者副本的空壳机制；应随真实 override 闭环一起落地 |

不能直接按字段名批量删除。应先由新模型接管其当前承担的保证，再删除旧分支并证明行为仍被覆盖。

## 建议的最小目标模型

下面是语义责任划分，不要求照此增加同名 manager、registry 或公开类。

1. 共享材质资产保存 family、默认参数、surface、纹理资产引用；它是共享默认值的唯一作者源。可以复用现有资源身份与子资源命名，不要求引入新 UUID 体系。
2. 实例只保存资产引用和显式 local overrides；某字段由 override 或资产默认值按固定优先级决定。无 override 的实例可以共享结果，override 存在时不改变资产。
3. 一个解析/编译边界从有效作者值及资源状态生成只读 runtime snapshot；组件和 pass 都不反向修改这个缓存。共享依赖由资产/解析层观察，使用者不负责重发布共享定义。
4. 渲染消费者读取 snapshot、surface 和 technique/layout 句柄；GPU 表示可按 pass/backend 分别缓存，并由 consumer 记录上传 revision。

`Effective = Apply(Asset.defaults, Instance.overrides)`

`Resolved = Resolve(Effective, ResourceState)`

`GPU = Encode(Resolved, PassLayout)`

asset revision、instance revision 与依赖资源 revision 应区分。纹理从 Loading 到 Loaded 只改变资源解析输入，不产生作者 override，也不清除作者来源。

材质 family 的参数和纹理能力应在一处声明，复用现有反射、TypeOps/facet、资源及 shader 生成设施。具体 family 的导入适配、shader 和必要的 pass technique 可在该 family 模块内实现；通用 resolver、场景联动和上传循环不再枚举 PBR/Phong/Unlit。先用第四种材质验证边界，再决定需要多少元数据，不预造万能插件系统或节点图。

## 具体重构方案

设计基线更新为 `6b1a5d987c3eb321fac75e99aa43c649f194c6ca`；本轮差异核对未见作者态/资源模型变化。本节把上一轮方向细化为实现建议，未修改引擎源码。

### 目标数据与所有权

| 角色 | 持有内容 | 写入者 / 生命周期 |
| --- | --- | --- |
| MaterialAsset（建议名） | 稳定 family 标识、该 family 的有类型作者参数、作者 surface、纹理资产引用与 UV/enable | 资产编辑/导入产生新版本；资源层持有与发布，渲染消费者只读 |
| 统一 MaterialInstanceComponent（建议名） | 一个材质来源和稀疏 overrides | 场景实例拥有值；编辑、脚本写入和反序列化通过同一事务入口 |
| 材质解析记录 | 输入 revisions、依赖 AssetHandles、订阅 tokens、当前只读解析结果 | 现有资源调度侧扩展材质处理器；不由会移动的 ECS 组件持有回调 |
| ResolvedMaterial（建议名） | 有效 surface、编码参数、已解析纹理绑定、family/technique 选择信息 | 解析器一次发布新结果；场景快照/帧录制持有结果或稳定句柄，旧结果可继续存活 |
| 材质 GPU 缓存 | arena、descriptor、上传版本和 GPU slot 身份 | 渲染消费者按 flight 管理；提交完成前不覆盖其内容 |

最终只保留一种 3D ECS 材质组件；PBR/Phong/Unlit 保留为作者类型和对应 technique 实现，退出 ECS 组件类型集合。建议统一组件命名为 MaterialInstanceComponent，避免与现有 MaterialComponent 模板同名；旧模板随 M2 删除，不引入兼容别名。组件不析构 runtime Material，不用一个 shared bool 同时表达写权限和销毁权限。

MaterialInstanceComponent 的 overrides 作为值保存。复制实体复制作者覆盖值，共享资产引用；为新实体建立独立运行时记录，不复制记录身份或订阅 token。组件移动不移动其外部运行时所有者。无需独立的、只用于容纳覆盖数据的 MaterialInstanceManager。

### 作者参数与覆盖的存储

作者类型保持强类型 C++ 结构与现有反射注册，例如 PBR 的 albedo/metallic/roughness，而不是把所有参数变成无 schema 的字符串字典，也不使用封闭的三类型 variant 作为扩展终态。

通用资产/组件通过反射的有类型值与 TypeOps 持有具体作者块；覆盖项由稳定反射字段路径及匹配字段类型的值组成。加载和提交时完成路径/类型/范围验证；有效作者块只在输入变化时合成。渲染热路径不解析 JSON，不查字段字符串。复用现有 TypeOps/MetaValue 和 ReflectionSerializer/ReflectionCopier 的能力；具体值容器的复制与销毁语义必须在首个纵向切片中证明，不能假定现有非拥有引用可以长期保存。

覆写的存在性是显式事实：即使本地 roughness 数值恰好等于资产默认值，只要 override 仍存在，它也不会跟随默认值变化。Revert 删除该字段 override，恢复继承。设置纹理为空路径是显式清空，与删除纹理 override 不同。surface 字段、纹理引用、enable 与 UV 都遵循相同规则。

来源用互斥表示：外部资产引用，或场景内联作者定义。内联定义服务程序创建/场景独有材质，与外部资产使用同一 schema、验证和解析函数，不能再拥有一条专用 runtime 发布路径。模型导入在导入期物化材质作者资产，运行时组件引用导入产物；未物化的过渡输入只能先转成同样的作者定义，不能直接创建共享 runtime Material。

Inspector 展示有效值并标明继承/覆盖；写回目标是资产编辑事务或实例 override 事务。禁止从 GPU/cache 回填作者数据，也不以“数值是否相等”判断继承。

### 接入现有资源与模块依赖

当前 [AssetRef](<../../../Engine/Source/Framework/Core/include/Core/Common/AssetRef.h>) 是 AssetRefBase + TextureRef/ModelRef，不是一个已经支持任意类型的模板。当前 [AssetManager](<../../../Engine/Source/Framework/Resource/include/Resource/AssetManager.h>) 也只有明确的纹理/模型加载入口。材质资产接入是本次需要做的一次能力扩展，不能在设计中视为已经存在。

建议沿现有 AssetHandle/AssetSlot/AssetObservers 增加 Material 资源和 MaterialRef；材质加载、缓存、reload 进入现有资源体系。增加材质 family 不再修改该资源入口。第一批必须贯通反射引用识别、依赖枚举和打包所用的同一份引用声明，不能只有桌面 renderer 认识材质文件。

材质作者契约放在现有 Resource/Core 的 CPU 数据层，不依赖 Render3D、descriptor 或 shader 生成头；Render3D 保存编码与 technique。现有 [MaterialSurfaceState](<../../../Engine/Source/Framework/Render/Render3D/include/Render3D/Material/MaterialSurfaceState.h>) 把作者字段与返回 RHI ECullMode 的方法放在一起，需要把纯作者值与反射定义归入 CPU 契约，把 cull/blend/depth 映射留在渲染侧。不能为了加载 MaterialAsset 让 Resource 反向依赖 Render3D。

注册资源类型和 shader/technique 时沿用现有 defer registration 与 facet 机制。不新设一套全局资源目录，也不为材质改写整个资源系统。

### 唯一发布边界与更新时序

1. 资产/实例编辑推进各自作者 revision；资源通知只标记依赖变化并入队。
2. 处理器在录制前取一致的资产版本、实例覆盖与资源槽 generation，验证并合成有效作者块。
3. family 编码器以该输入一次生成参数、纹理绑定和有效 surface；成功后整体发布新的只读结果。已有 Loading/Failed 占位与采样 gate 语义继续由现有 slot 发布规则决定。
4. 帧准备消费已发布结果，准备本 flight 的 GPU binding；录制只消费准备好的 binding。

共享资产的公共依赖由公共解析记录观察一次。实例记录只增加本地覆盖引入的依赖；相同资源槽的真实加载仍由资源层共享。公共依赖改变时显式使依赖实例失效，不能让某个实例重新发布资产。移除使用者后取消不再需要的记录与订阅，token 与 AssetHandle 共存，遵循现有 observer 生命周期。

未知 family、非法覆盖路径或不支持的 technique 必须给出明确错误；纹理加载失败的既有占位策略不等于允许把未知材质静默换成 PBR。

### 扩展接口和 shader 契约

每个 family 在自身定义处注册一个材质能力 facet：作者 schema、纹理字段与槽语义、导入映射、作者值到 shader 数据的编码、支持的 technique。通用服务通过该 facet 工作，不包含 PBR/Phong/Unlit 名单。导入端按稳定 family 标识和已注册的导入能力选择转换器，退出固定 EModelMaterialType switch；不能只把 switch 从 resolver 挪到导入器。注册调用可由已有静态初始化路径完成，不另建易漏的 ensureRegistered 调用链。

technique 明确其 pass 用途（如 forward opaque/transparent、GBuffer）和 shader/layout/pipeline 创建与绑定行为；pass 保持附件、光照、排序和提交职责。传给 pass 的是准备后的 technique/binding，不是必须再由 central switch 下转型的 void* 材质。

相同 PBR 参数、TextureParams 和槽顺序由公共 Slang 材质契约定义一次，forward/GBuffer 导入它；C++ 使用生成类型。作者 schema 与 GPU schema 属于不同契约，通过一个 family 编码器连接。不同 pass 确实需要不同数据布局时允许不同编码，禁止同构数据逐字段搬运成为长期桥接层。

Deferred 的 shadingModelID 分派也要在边界内诚实处理：兼容既有 GBuffer 契约的 family，其光照实现和标识在 family 定义/生成声明中接入，再由生成链构造公共分派；不保留“CPU 已开放，LightPass 仍靠手工改 switch”的完成口径。改变 GBuffer 通道、引入新光照阶段属于管线能力扩展，单独设计，不承诺一个 facet 能表达所有算法。

### GPU 存储和身份

CPU runtime 身份使用稳定记录身份与 generation；revision 描述同一记录内容变化，不用 revision 或参数指纹充当对象身份。GPU cache 的比较至少包括记录身份/generation 与所消费的内容/资源 revision。对象复用同一槽位时必须视为新对象。

材质 arena/resource descriptor 使用按 flight 隔离的可写存储。帧准备在当前 flight 已安全回收后统计容量并准备上传，录制中不 reset pool、不增长 arena。提交持有 descriptor/arena/纹理资源的保活引用到完成；替换 CPU 结果不释放旧帧仍引用的数据。复用现有 FrameRecording/retired resources 机制，不另造 GPU GC。

这会按 flight 增加 GPU 存储，换取明确的写入隔离；暂不设计 bindless、跨实例内容去重或复杂增量压缩。先保持现有 arena/动态 offset 的跨 Vulkan、GL/GLES/WebGL2 契约。

### 迁移批次（实施建议，尚未开始）

| 批次 | 单一验收目标 | 改动闭包与必须删除项 |
| --- | --- | --- |
| M1 | PBR 资产/实例在真实渲染中形成完整新闭环 | CPU 作者契约、材质引用/资源加载、统一组件、覆盖编辑与序列化、资源依赖通知、公共 Slang 参数、forward/GBuffer technique、flight GPU 存储；PBR 导入/创建/加载改走同一路，移除其 adopt/shared 专用发布和组件 runtime 销毁 |
| M2 | Phong/Unlit 迁入并撤掉旧模型 | 复用 M1 的 schema/facet 接口；清除三类旧 ECS 组件、旧 factory definition registry、模型 runtime shared cache、provenance/adopt/publishedPaths 和未消费 row 机制；旧 factory 如还有必要，只能是非权威缓存分配实现 |
| M3 | 扩展边界被独立 family 实证 | 用有独立作者字段和纹理槽的测试 family 验证现有 pass 契约；只加 family 实现、shader 和定义/生成声明，通用 resolver/linkage/serializer/RHI 不增加类型分支；复核 default/override/async/flight 行为 |

M1 是纵向闭环，不能把“头已写完”“句柄已分配”当交付。内部可以按依赖顺序实现，但首个可交付 checkpoint 必须真实出帧；已知 GPU flight 问题若仍破坏该闭环，必须在 M1 接管它，不能以作者模型已正确为由排除。

M1 可以与尚未迁移的 Phong/Unlit 旧实现短期并存，但不为旧 PBR 格式保留兼容读取；M2 结束不允许双架构继续存在。内容、脚本、反射字段路径、prefab overrides、示例和测试在各自切换批次一起更新，仓库未 release，不新增迁移器或 legacy aliases。

每批验证：作者语义 CPU 测试 → 实际 observer/异步资源链 → Vulkan 与 GL 设备用例 → 对应示例真实启动、固定帧退出 0。覆盖 shared asset 编辑/实例覆盖/Revert、Loading→Ready/Failed、Mask/Blend/double-sided、组件克隆/移动/删除、材质槽复用、容量增长与两帧在途。Vulkan validation 必须显式配置层路径并确认层实际加载；单测通过不能替代真实应用门禁。

实现前按现有 worktree 流程隔离并核对其他渲染线冲突；提交以完整能力 checkpoint 为单位，代码、验证和 progress 一起记录。计划不预设工作量天数，代码清理数量仅作减法审查，不能替代行为验收。

## 验收要求与实施边界

1. 编辑共享资产会更新全部实例；编辑一个实例只影响该实例；Revert 删除 override 后恢复继承，不复制一份默认值来伪装继承。
2. 模型导入、手写场景和程序创建都进入相同作者模型及发布链；不能另有 shared 专用 surface/texture 初始化路径。
3. 删除全部 runtime/GPU cache 后，使用相同作者态和资源输入可重建相同语义结果；缓存不是保存/Inspector 的权威。
4. 纹理异步完成不改变作者 revision、override 或序列化内容；同一共享依赖由两个实例以不同顺序观察，结果一致。
5. 参数、surface、纹理绑定从同一有效材质输入发布；forward/deferred 对同一 surface 和共同参数语义一致。
6. 加入一个兼容现有 pass 契约的第四种材质，改动局限在 family 实现、shader/technique 和一处定义/组装声明；通用 resource processor、linkage、序列化与 RHI 不新增类型分支。导入新文件格式是另一项能力，不混进此判据。
7. 相同 PBR GPU 参数只声明一份；不同布局必须有明确、局部的编码关系，不以复制同构 struct 维持同步。
8. CPU/GPU 生命周期问题仍需修复；它们是实现正确性的验收项，不能替代上述架构验收。

若进入实施，第一步应落定资产与实例编辑语义，再用一种材质完成导入→编辑→异步解析→forward/deferred 的纵向闭环，然后迁移其他材质并删除旧路。未发布资产格式可直接更新，不同时长期保留两种权威模型。当前不创建实施进度，不执行重构。

本轮只做源码架构分析，无构建或运行测试结果。文档 lint 在前轮已因 uv 全局缓存访问被沙箱拒绝，当前未取得通过结果。

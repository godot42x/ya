# 资产与材质闭环实施计划

状态：2026-11-13 已获批准，进入实施。架构规则只写在 [契约](contracts.md)，选型理由见 [决定](decisions/README.md)，状态见 [当前状态](current.md)。

## 1. 目标：五个闭环场景

全部做到才算完成：

1. 把 glTF、GLB、OBJ 或 PNG 放进内容目录，编辑器或 ./ya asset import 完成导入；导入设置可编辑、保存、重新导入。
2. 新建材质，或从模型里提取材质，赋给某个网格的某个槽；保存后重新打开，结果一致。
3. 在编辑器里或用 ./ya asset mv 移动、改名纹理、材质、模型，所有引用仍然有效。
4. ./ya package 打出独立运行包（当前以 Vulkan 原生包验收；GL / WebGL2 待后续从 `oldmain` 分支批判性整理 pick 后再补验），包里只含被用到的资产，脱离仓库目录能运行。
5. 在外部修改源文件后重新导入：场景里的覆盖和引用不丢；消失的子资产被列出来，可以重链。

## 2. 起点

本线从 main 的干净基线（0ce3c4350）从零实施，不与任何历史分支、旧计划或旧工作区混用。

- 主线现有、直接复用：Core 的 64 位实体 UUID（Core/UUID）、VFS（Core/System/VirtualFileSystem）、OsProcessLock；Resource 的 AssetManager、AssetTypeRegistry、AssetSlot、路径加槽位的 AssetRef/DocumentAssetRef、简单 type+properties 侧车 AssetMeta；Render3D 的 PBR/Phong/Unlit/Simple 材质组件与 MaterialFactory；Script/ya_tools/package/bundle.py 只打构建产物、不按资产闭包。
- 主线尚缺、由本线新增：128 位 AssetId、Core 严格 JSON 解析、Core 文件原子替换、owner-schema 侧车、AssetRegistry、UUID 引用、Derived、导入器与产物解码器、`AssetOperations` 闭包、ya asset 命令、预制体与实例、glTF 导入、MeshRenderer / SkinnedMeshRenderer / Animator。
- Core/UUID 保留给实体 id，不与 128 位资产身份混用。
- 实施在独立 worktree 进行，构建只走 Script/agent/ya_build.py。

## 3. 每个任务都要遵守

- 动手前读契约对应章节，再查代码索引和源码确认已有入口；只扩展已有公共层，不另造一套。
- 一笔提交对应一个可验收能力：代码、测试、内容改写、代码索引、计划记录放在同一笔。每笔都能构建，ya-testing 全部通过。
- 改格式的那一笔，同时改完所有内容（Example、Engine/Content、测试夹具），不留旧读法。批量改写用一次性脚本：脚本放进证据目录，路径写进能力记录，不入库。
- 旧系统在迁移期只删不改：被替代的旧类型，在它最后一个用户迁走的那一笔里删除；不给旧路径写适配层。P1 的引用类型替换是唯一例外，它是机械替换。
- 构建只走 Script/agent/ya_build.py；Python 只用 uv run --python 3.12；截图只走 ./ya control。
- 证据写进 .verify-logs/<任务>-<随机串>/，只新增，不删除。
- 每个阶段完成后：一名 reviewer 做一轮完整审查，Lead 核验。不安排第二轮外审。
- 契约没覆盖到、或与代码事实冲突时，停下来向 Lead 报告具体冲突，不自己发明规则。同一缺陷修到第三处时，停下来重新审视模型。
- 禁止项见契约 §7。

## 4. 阶段总览

| 阶段 | 能力 | 阶段结束时可运行的东西 |
| --- | --- | --- |
| P1 | 资产身份、扫描索引与命令面 | 所有示例在编辑器和开发态运行时照常加载；`where/check/mv/rm` 闭环 |
| P1.5 | 扩展点：类型自述、一次收集 | 新增一种资产类型不用改 Core |
| P1.6 | 路径类型化与 Lua 原生搜索 | 上层隐藏挂载拼写，Lua 走 `package.path` 裸名 `require` |
| P1.8 | 外部挂载元数据 `Project://.ya-meta/` | 不在 `Content/` 内的外部/只读资产经 `.ya-meta/<Mount>/` 获得身份与覆盖 |
| P2 | 包清单与按 UUID 闭包 | 2DRpgPrototype、GreedySnake 的原生包脱离仓库独立运行 |
| P3 | 导入框架、Derived 与纹理产物 | 删掉 Derived 后 import 全量重建；P2 的包改用产物后仍可运行 |
| P3.5 | 命令与路径收口 | `ya-deps` 并入 `ya-asset deps/types`；跨平台非法路径段在构造、解析、侧车与扫描处一致拒绝 |
| P4 | 材质资产与 MeshRenderer | HelloMaterial 基础几何体在 Vulkan 下截图与改写前一致 |
| P5 | 预制体与实例 | 用户自建预制体放进场景、覆盖、保存重开一致，并能打包 |
| P6 | glTF 导入 | 两个共享纹理的 glTF 模型以预制体放进场景，打包运行 |
| P7 | 迁移模型场景并删除旧链 | HelloMaterial 全部场景打原生包运行；ModelComponent 等已删除 |
| P8 | 编辑器闭环 | 五个闭环场景都能在编辑器里完成 |
| P9 | 平台矩阵与替换 main | 当前激活的 Vulkan 平台格全部通过后替换 main（GL/WebGL2 另起从 `oldmain` pick 专项） |

P1 到 P7 严格串行（P3.5 紧随 P3）。P8 在 P6 完成后可以与 P7 并行：P8 只写 GameEditor，P7 不写 GameEditor。P9 最后做。

执行顺序：P1（含第 5 步 `mv`/`rm` 收口，P1.5/P1.6 已先行完成）→ P1.8（`Project://.ya-meta/` 外部资产元数据）→ P2 → P3 → P3.5 → P4 → P5 → P6 → P7（P8 在 P6 后可与 P7 并行）→ P9。GL / WebGL2 当前不在构建目标内，本线只做 Vulkan 下的架构重构与验收，后续再从 `oldmain` 分支批判性整理 pick。

## 5. 任务卡

### P1 资产身份与注册表

按下面五笔提交（挂载表与拼写先行，理由是 [D4](decisions/D4-mount-table-and-spelling.md)）：

1. Core 底座：新增 128 位 AssetId 值类型（generate 用 std::random_device 取 128 位并置 v4 版本位与变体位；parse 只收契约 §3 的文本；format、比较、hash）。复用 Core/Common/JsonDocument 的 parseJsonDocument 做严格解析（拒绝重复键），不重造。新增 Core/Os/File 原子读写：同目录临时文件 + 写后回读校验 + rename 发布，读取按句柄类型检查避免把目录/FIFO 当流打开；返回 EFileReadResult/EFileWriteResult 枚举。测试：往返、拒绝大写与无连字符、拒绝长度不对；严格解析拒绝重复键；原子写覆盖与缺父目录报错。
- 挂载表与拼写：挂载表归 VFS（`FMountPoint{root, order, readOnly}`），三个挂载（`Engine://`、`Project://`、`ProjectContent://`）由 `mountProjectRoots` 注册，拼写只有 `Mount://rel`，解析与规范化只在 `VirtualFileSystem::resolveSpelling`，反向构造 `toVfsPath` 用同一张表；删掉 `FContentMount`、顺序/嵌套合并/根末段启发式与 `EngineContent` 特判。运行时（GameRuntime 注册）与工具同一函数（[D4](decisions/D4-mount-table-and-spelling.md)）。测试：三挂载各自解析、`Project://Content/...` 规范化为 `ProjectContent://...`、无挂载 `MissingMount`、`Engine:/x`/`Engine:x` `MalformedSpelling` 且带正确写法、内容根在引擎树内只注册一个、物理路径→拼写→`translatePath` 往返、逃逸拼写读不到。这一笔是**原子迁移**：挂载表、生产者、内容数据与断言同一次落盘，旧拼写分支直接删（见 D4「原子迁移」）。
3. 侧车与注册表：AssetMeta 增加 uuid、subassets、retired、remap 四个通用字段，settings 保持不透明 JSON，不解释任何具体字段。所有被引用的原生文档类型在顶层加 uuid；实现者先从 AssetTypeRegistry、AssetDomain 和依赖扫描器的 producer 列表拿到完整清单，写进 P1 能力记录。Resource/Core 新增 AssetRegistry：扫描内容根，建立 uuid → 记录与 path → uuid 两张表，按契约 §6.1 出诊断；只做身份与扫描，不存依赖边（边界见 [D2](decisions/D2-registry-index-boundary.md)）。编辑器和工具扫描时给缺侧车的源文件创建侧车，运行时不写文件。此时引用仍是路径。测试：重复 uuid、侧车缺源、原生文档缺 uuid。
4. 引用切到 UUID：AssetRef<T> 只持有 AssetId 和 hint，codec 按契约 §4.1。目标形态只剩 AssetRef<T>（有类型）和 AssetId（无类型）两种，AssetAddress、DocumentAssetRef 在这一笔删除，原有用户改用这两种。改到的头文件里原始函数指针成员改成 std::function 或虚接口。AssetManager 加载入口改成按 AssetId：先查注册表拿到路径，再调现有按路径加载器（P3 再改为读产物）。依赖索引节点键改为 AssetId 或非资产路径二选一。依赖边只来自声明的 producer：Core 新增按文件后缀注册的 producer 注册表（最长后缀匹配、重复后缀报错、handler 用 std::function），五个 producer 是 scene（反射遍历组件字段，未注册组件类是诊断）、Tileset（atlas）、SpriteAnimationSet（反射遍历）、.yaui（behaviour 载荷里的挂载名字面量）与 Lua（挂载名字面量，拼接出来的字面量不算边）；Resource/Core 的扫描驱动从 AssetRegistry 的记录出发逐 owner 写 setDependencies，缺 producer、文件读不了、uuid 未解析都是诊断而不是空边。保存时刷新 hint。内容改写：全部 {"path": ...} 改成 {"uuid", "hint"}。测试：旧 path 字段失败、kind 不符失败、移动文件后仍能解析；第 3 步扫描器另加一个场景引用 3 张纹理 + 1 个不存在的 uuid ⇒ referencersOf(该纹理)=3 且恰好 1 条悬空诊断，.yaui/Lua/Tileset/SpriteAnimationSet 各至少 1 条边，没有 producer 的文档类型出诊断而不是零边，同一文件扫两次边一致、删掉声明后引用者清空。
5. 命令：`./ya asset where <uuid|路径> | check | mv <源> <目标> | rm <路径>`（现状：`where`/`check` 已随第 4 步落地；`mv`/`rm` 排在 [P1.5](#p15-扩展点类型自述一次收集) 之后，不与扫描同笔）。宿主是 `Engine/Programs/AssetCLI`（target `ya-asset`，链接闭包按 [D3](decisions/D3-command-host-and-write-authority.md) 只到 `ya-engine`，不复制引擎），where/check/mv/rm 的实现是 Resource/Core 的 `AssetOperations` 单一对象，CLI 与将来的编辑器共用。check 给一个内容根出契约 §6.1 诊断（缺内容根、侧车缺源、原生文档缺 uuid、引用悬空、kind 不符都是 error，覆盖缺口是 warning）；mv 先算引用者再两步移动（源 + 侧车）并可回滚，移动后重扫校验 UUID 身份与引用，默认 dry-run、`--apply` 落盘；rm 有引用者时默认拒绝并列出，`--force` 才删并清侧车。写前按 D3 探活实例，读命令不取锁。声明拼写只经 Registry 解析（[D4](decisions/D4-mount-table-and-spelling.md)）。`./ya asset check` 依次扫全部 Example 与 Engine/Content。

验收：./ya asset check 0 错误；

P1 边界说明：`Engine://Content/` 自有资产使用源旁侧车共享权威 UUID；不在 `Content/` 中的外部/只读挂载资产（如 `Engine://ThirdParty/...`）在紧随 P1 之后的 [P1.8](#p18-外部挂载元数据-projectya-meta) 通过 `Project://.ya-meta/<Mount>/` 引入。

每个 Example 用 ./ya control start 打开默认场景，跑 60 帧后退出码 0；把一个被三处引用的纹理 mv 到别的目录再启动，截图与移动前一致。

### P1.5 扩展点：类型自述、一次收集

见 [D5](decisions/D5-extension-points.md)。两笔，都在第 4 步之后、第 5 步 `mv`/`rm` 之前。

1. AssetRef 注册与加载 seam：`IAssetRefResolver` 改成 `acquire(type_index_t refType, const AssetId&)` 返回非模板 slot 基类（带 `state`），`AssetRef<T>` 的 `rebind()`/`getResolveState()` 各留一份模板实现；每种 ref 在自己的类型上自述 `assetTypeDesc()`（名字、显示名、扩展名、资源类型），扩展名列表从 `Core/AssetRef.cpp` 移出；注册改为 `ClassRegistry::forEachClass` 遍历 `isDerivedFrom(AssetRefBase)` 的类型一次收集，并跟随注册表版本变化重新收集；删除 `BuiltinAssetTypeRegistration` 手列清单与 `acquireTexture/acquireModel`。测试：在测试里新增一个 ref 类型、不改 Core 任何文件，它能被注册、序列化、解析；A 的 AssetRef 测试、`./ya asset check`、三个 Example 各 60 帧复验，线格式不变。
2. ~~组件声明 seam~~：方向取消。给组件加“JSON 引用收集器”是在替“脚本不是资产”打补丁；改由 [D7](decisions/D7-script-assets-and-sidecars.md) 的 P1.7 让脚本有身份，扫描器不需要任何组件分支。原提交 `aa44d3093` 保留在 `refs/backup/assets-p15-2-facet`。

验收：D5 的两条判据（新增类型不改 Core、新增手写组件不改 producer）都成立，且上面数字与 A/B 的既有验收原样复验。

### P1.6 路径类型化、Lua 走原生 package.path（已完成 `c434399af` + `84e26fc62`）

见 [D6](decisions/D6-project-layout-and-registration.md)（第五版）。

- `FPath{mount, relative}` + `FPaths::ProjectDir/ProjectContentDir/EngineDir/EngineContentDir`；VFS 的 IO 收 `FPath`，`resolveSpelling` 降为边界解析；`contentDir` 是 `ProjectContentDir()` 的根；删 `game::mounts::*`、`GameRoot` 别名挂载、`FileExplorer` 按名排序、`hasContentComponent` 与 `filename()=="Content"`、`ASSET_CHECK_ROOTS`、`--content-root` 缺省。
- Lua：宿主用 `FPaths` + `translatePath` 把引擎 Lua 目录与项目 `Scripts` 目录**追加**进 `package.path`，业务只写 `require("Quests")`；不覆盖用户条目、不出现 `://`、没有名字空间注册表。
- 验收（实测）：`PathTest`/VFS/`AssetPathNormalization`/`AssetDependencyScan`/`LuaModulePathTest`/`GridMoverLuaTest`/`TickOrderTest`/`AssetOperationsTest` 36/36；四个 Example 60 帧 exit 0 且 `Lua script error` 0；`./ya asset check` 五根 0/0、2DRpg 123/201；临时项目 `contentDir: "Assets"` 下 require 与 check 照常。

### P1.7 脚本资产化：延后（见 D8）

不进当前闭环。本计划剩余的打包/导入/材质/预制体都不依赖它。做的时候必须：类型由 Lua 插件注册（Core 不含 Lua 类型）、模块名不含 contentDir、场景引用改 `AssetRef<LuaScript>`。当前欠账记在 [D8](decisions/D8-lua-script-assets-deferred.md)。

### P1.8 外部挂载元数据 `Project://.ya-meta/`

见 [D9](decisions/D9-external-meta-and-engine-content.md) 与契约 §4.2/§6.1。排在 P1 `mv`/`rm` 收尾之后、P2 打包之前。

- `AssetRegistry` 扫描除各内容根外，叠加扫描当前项目的 `<projectRoot>/.ya-meta/<Mount>/<rel>.ya-meta.json`：
  - 目标外部文件无源旁侧车（如 `Engine://ThirdParty/...` 只读子模块）：由 `.ya-meta/` 侧车提供项目内权威 `uuid`、`settings`、`subassets`；
  - 目标外部文件已有源旁侧车（如 `Engine://Content/...` 共享内置资产）：沿用上游 `uuid`，合并项目 `overrides` 并校验 `basedOn` 摘要（失配出 `UpstreamChanged` 警告）。
- `ensureSidecarFor` / 导入与工具写侧车：目标位于当前可写内容根内写源旁；否则写 `<projectRoot>/.ya-meta/<Mount>/<rel>.ya-meta.json`，绝不向只读或跨项目挂载写文件。
- 测试：只读挂载资产不拷贝进 `Content/` 即可建 `.ya-meta/` 侧车并按 UUID 解析；`Engine://Content/` 资产被项目 override 后不污染引擎侧车，上游变化触发 `UpstreamChanged`；`./ya asset check` 覆盖 `.ya-meta/` 缺源诊断。

### P2 包清单与按 UUID 闭包

- 新增 `AssetOperations::dependencies`（命令 `ya-asset deps`）：输出每个资产的 uuid、kind、当前文件。bundle.py 从根集合按契约 §6.5 求闭包，每个资产的文件按内容 SHA-256 命名放进 Assets/<前两位>/，写 Assets/manifest.json（契约 §4.9）。非资产文件（shader、字体、被 `require` 的 Lua 库）照旧按路径复制；`LuaScript` 资产走闭包（[D7](decisions/D7-script-assets-and-sidecars.md)）。
- 打包运行时：AssetRegistry 从 manifest 构建，不扫描；按路径查找（defaultScene、scene.load）走 manifest 的 path 字段。
- 闭包里出现 manifest 还表达不了的资产（P7 前的模型源文件）时，打包失败并写出文件名，与现状一致。
- 测试：打包模式下请求包外路径会失败并记录；manifest 每个 uuid 都有文件且内容摘要一致。

验收：2DRpgPrototype、GreedySnake 跑 `./ya package <项目> --smoke-run`（原生 Vulkan 包），退出码都是 0；包目录里找不到 `.ya-meta.json`、`.ya-meta/`、源模型和 `Derived`。（Web 包待后续从 `oldmain` 整理 GL/WebGL2 后补验。）

### P3 导入框架、Derived 与纹理产物

- Resource/Core 新增导入器接口：类型名、版本常量、settings schema、import(上下文) → 产物。注册走现有 ProducerDeclaration 后缀表，不另建格式表。导入上下文负责读取输入并记录摘要、写产物、按标签分配子资产 uuid（规则见契约 §6.2）。
- 实现契约 §4.5 的 Derived 布局与发布流程，ProcessLock 名为 asset-import:<uuid>。命令 ./ya asset import <路径>|--all [--force]。.gitignore 加 /Derived/。
- 新增产物解码器注册表（format → 解码器）。AssetManager 加载改为：记录 → manifest 产物 → 解码器。
- 纹理导入器产出 image-v1，file 写 @source；设置沿用现有纹理导入设置。GPU 纹理资源键按契约 §6.4。
- 编辑器启动扫描后同步导入所有过期资产并显示进度。YARuntime 开发态遇到缺失或过期产物时报错，不导入。
- 测试：buildKey 随任一输入、设置或版本常量变化；generation 写一半失败时 current.json 不变；两个进程同时导入同一资产时串行执行。

验收：删除 Derived 后跑两次 ./ya asset import --all，第二次报告 0 个导入；两次之间 Derived 字节一致；P2 的两个项目重新打包，冒烟仍通过。

### P3.5 命令与路径收口

- 删除 `Engine/Programs/AssetDeps`（target `ya-deps`），把闭包求解与 `--asset-types` 打包策略移入 Resource/Core 的 `AssetOperations`（`dependencies` / `assetTypes`）；`Engine/Programs/AssetCLI` 暴露 `ya-asset deps ...` 与 `ya-asset types ...`，`./ya asset deps|types` 透传，`bundle.py` / `test_package.py` / `Script/ya_cli/commands.py` 与 `Programs.xmake.lua` 同步改为 `ya-asset`。
- `DerivedCache::defaultRoot()` 优先取 VFS `Engine` 挂载根的父目录下的 `Derived`，仅在没有 Engine 挂载时回退当前目录。
- 跨平台路径字符：`FPath.mount` 非空 ASCII 字母开头，其余仅 `[A-Za-z0-9_-]`；每个非空 `FPath.relative` 段拒绝 `: * ? " < > |`、`0x00–0x1F` 与尾随空格/`.`；构造抛 `std::invalid_argument`，`parse` 返回 `EPathIssue::Malformed`。`ensureSidecarFor` / `AssetOperations::move` 同样拒绝，`AssetRegistry` 扫描已有非法段时出 `InvalidAssetPath` 错误诊断。
- 清理旧单冒号用法：集成脚本与 `DocumentAssetOpenClosedTest` 改为 `Mount://...`；`VirtualFileSystemMountsTest` 的负例保留。

验收：`PathTest` 覆盖 `a:b.png`、`Engine://foo:bar.png`、`*?"<>|`、控制字符与尾随空格/点；`AssetRegistryTest` / `AssetOperationsTest` 验证 `:` 文件名出错误；`DocumentAssetOpenClosedTest` 不再生成 `YaToyTest:*`；构建目录无 `ya-deps`；`./ya b ya-asset ya-runtime ya-game-editor ya-testing`；`bundle.py --self-test`、`test_package.py`、2D/Greedy/Hello 冒烟、五根 `./ya asset check`、docs lint 全通过。

### P4 材质（双子结构槽：`asset` + 强类型 `inPlace`）与 MeshRenderer

> P4 之后的材质单一声明/生成/注册收敛见 [材质单一真相（M 系列）](material-single-truth.md)；P4 只记录初始材质槽与 Inspector 能力。

- 原地材质 `FInPlaceMaterial`、双子结构槽 `FMaterialSlot{asset, inPlace}` 与 `.ya.material.json` 按契约 §4.3 与 [D10](decisions/D10-inplace-and-asset-materials.md)（第二版）：运行期直接持有 `YA_REFLECT` 强类型参数结构体实例（严禁 `nlohmann::json` 参数黑盒），序列化扁平写出 `family`、可选 `parent` 与稀疏变更字段。`pbr`、`phong`、`unlit` 通过 `registerFamily<ParamsT>` 登记。
- Render3D 运行时编码器把生效参数实例编码进 `MaterialFactory` 的 `PBR`/`Phong`/`UnlitMaterial`；共享同一材质资产 UUID 的多个实体复用同一个运行时 `Material*`（同一 `materialIndex` 合批）。用测试注册第 4 个 `YA_REFLECT` family 验证开闭。
- `MeshRendererComponent` 持有标准 `MeshAssetRef mesh`（继承 `AssetRef<Mesh>`，经 `"builtin"` 解码器接 `PrimitiveMeshCache` 槽位，强制带可读 `hint` 如 `Builtin://Mesh/Cube`）与 `std::vector<FMaterialSlot> materials`。
- `GameEditor` 为 `MeshRendererComponent` 注册专属 Inspector 面板：支持选 `asset`、`asset` 为空时直接在组件面板内选 `family` 并通过 `PropertyGraph` 编辑强类型 `inPlace` 参数，以及「另存为材质资产」与「Make Unique（拷为原地材质）」；双击 `.ya.material.json` 同样复用反射属性面板编辑。
- 内容改写（严守 [D10](decisions/D10-inplace-and-asset-materials.md)）：仅转换挂有 `StaticMeshComponent` 且 `_primitiveGeometry != None` 的基础几何体实体（严禁触碰 `Suzanne`/`Backpack` 等 `ModelComponent` 实体或 `TerrainComponent` 实体，留待 P7 统一迁移并彻底删除三个旧材质组件）。单次使用的几何体材质写 `inPlace`，仅多实体真实共用的材质提取为 4 份具名 `.ya.material.json`。
- 删除 `MaterialComponent` 的 `_materialPath`。

验收：改写前后，`HelloMaterial` 与 `PerfLab` `Meshes_1000` 在 Vulkan 下各截图一张对比（平均差 ≤ 0.5/255，`>8/255` 像素 ≤ 0.1%），且额外对准 `Suzanne` 验证模型实体未被误伤；所有场景 `mesh` 引用均带 `Builtin://Mesh/<Name>` 可读 `hint`；单测覆盖双子结构槽、强类型 `inPlace`、材质文档、`parent` 覆盖、引用扫描与第 4 family；在组件 Inspector 里直接改 `inPlace` 属性、一键另存为资产，保存重开后截图一致。

### P5 预制体与实例

- Scene 实现契约 §4.7 的 .prefab.json 加载（扫描器已认这个后缀），以及 §4.8 的场景实例条目、展开、PrefabNodeComponent、覆盖存在性、预制体变化后重新展开、保留未解析的覆盖。
- 编辑器最小支持：把预制体拖进场景生成实例；Inspector 编辑实例节点的字段时写入覆盖，显示覆盖标记和 Revert；把实体子树另存为 .prefab.json。
- 测试：展开、覆盖、Revert、预制体增删节点后重新展开、未解析覆盖原样保存、带实例的预制体被拒绝。

验收：一个手写预制体（两个 MeshRenderer 立方体）放进 HelloMaterial 两次，两份实例各自覆盖材质；保存后重新打开截图一致；打包后运行。

### P6 glTF 导入

- Resource/Loader 的 glTF 导入器用 tinygltf 读取，沿用已审的校验：GLB 分块按 2.0 规范（未知 chunk 忽略）、PNG/JPEG 魔数加解码加 MIME 三者一致、不支持的必需扩展和稀疏 accessor 拒绝。
- pbr family 增加 glTF 金属粗糙度模型需要的字段（metallicRoughness 与 emissive 纹理槽、emissiveFactor、alphaMode、alphaCutoff、doubleSided），并在同一笔里让 Slang PBR 着色器与当前激活的 Vulkan 后端支持它们。验收用 Khronos 样例的参考图目视对比。
- 材质 GPU 契约以 Slang 为唯一定义：PBRParamsData、6 个 GPU 纹理绑定（packed metallicRoughness 一张图同时供 G=roughness、B=metallic）、按飞行帧的描述符缓存、MASK 用 alphaCutoff discard。
- 产物按契约 §4.6：glb-v1（去掉材质、纹理、图片）、内嵌图片 image-v1、material-v1（pbr family，映射 metallicRoughness、emissive、alphaMode、alphaCutoff、doubleSided）、prefab-v1（节点层级生成 MeshRenderer、SkinnedMeshRenderer、Animator）。导入设置里的 materialFamily（pbr 或 phong，默认 pbr）决定材质映射到哪个 family。
- 外部图片 URI 映射到纹理资产 UUID；不在同一挂载根内时导入失败。
- 实现标签规则、重新导入、retired，以及 ./ya asset relink <源> <旧标签> <新标签> 和 ./ya asset extract <源> Material/<名字> <目标路径>。
- Render3D 新增 SkinnedMeshRendererComponent（mesh、skin、materials）和 AnimatorComponent（clips 数组、当前 clip、speed、loop、playing）。网格、蒙皮、动画的解码器从 glb-v1 产物按 entry 取数据。
- 测试夹具放在 Engine/Test/Fixture/AssetClosure/：一个静态 glTF 和一个带骨骼动画的 glTF，共享一张外部 PNG。单测覆盖：标签规则、重新导入保留 UUID、改名的网格进入 retired、relink、remap、extract、内嵌图片、共享外部图片只解析成同一个 AssetHandle。

验收：HelloMaterial 新增 AssetClosure.scene.json，两个模型各放两份实例，其中一份覆盖材质；原生打包 `--smoke-run` 退出码 0，并截图。

### P7 迁移模型场景并删除旧链

- 新 target Resource/Import：基于 assimp 把 OBJ、DAE、FBX 转成与 glTF 相同的产物（glb-v1、material-v1、prefab-v1）。只有编辑器和 AssetCLI 链接它；YARuntime 与 Web 构建不链接 assimp。
- 第三方只读子模块里的模型（如 `Engine://ThirdParty/...` 下的 nanosuit、dancing_vampire、Sponza01）直接通过 P1.8 的项目 `<projectRoot>/.ya-meta/Engine/ThirdParty/...` 引入身份与导入设置，无需复制大文件进 `Content/`。PerfLab 按需下载的素材被 gitignore、侧车入库；`check` 遇到被 gitignore 的缺源只报警告。
- 内容改写：ModelComponent 实体改成预制体实例。_flipImportedTextureV 移进侧车 settings；_materialType 变成 materialFamily 设置；_customMaterialPath 变成 remap。SkeletonAnimatorComponent 改成实例根节点上 AnimatorComponent 的覆盖。
- 删除：ModelComponent、ModelInstantiationSystem、ManagedChildComponent、MeshSource、StaticMeshComponent、SkinnedMeshComponent、Phong/PBR/Unlit 材质组件与 MaterialComponent<T>、SkeletonAnimatorComponent、Loader 里的 AssimpImporter、按路径加载的 Model 资产与 AssetDomain<Model>。

验收：git grep 上面这些类型名结果为 0；HelloMaterial 全部场景在 Vulkan 下与迁移前截图对比，超出 P4 阈值的差异只允许来自 family 映射，并逐项列出；`./ya package HelloMaterial --smoke-run` 退出码 0；YARuntime 的链接命令里没有 assimp。

### P8 编辑器闭环

- 内容浏览器：隐藏 .ya-meta.json；源资产可以展开，按 Prefab、Meshes、Materials、Animations、Textures 分组；缺失和出错的资产显示标记。
- 拖拽：源资产或 Prefab 生成实例；Mesh 生成带 MeshRenderer 的实体；Material 拖到材质槽上即赋值。
- Inspector：源资产显示导入设置（编辑侧车，Apply 触发重新导入）；导入的子资产只读；材质子资产有“提取”按钮；显示 retired 列表和“重链”。
- 移动、改名、删除调用 AssetRegistry，与 ya asset mv、rm 是同一份实现。实例显示覆盖标记、Revert 和未解析覆盖列表。

验收：五个闭环场景逐一用 ./ya control 驱动或手工完成，每个场景一组截图证据；完成后 ./ya asset check 0 错误。

### P9 平台矩阵与替换 main

- 平台格：macOS Vulkan、Windows MSVC Vulkan（GL 与 Web WebGL2 不在本线阻塞，留待后续从 `oldmain` 分支批判性整理 pick 后单独建专项验收）。每格都要：构建、ya-testing、AssetClosure 场景截图、`package --smoke-run`。没跑过的格子标为未验证，不能写成通过。
- 历史按阶段整理成能力提交，保留回退引用。用户确认后用 CAS 替换 main。

## 6. 验收记录

每个阶段一份 checkpoints/<阶段>.md，不超过 40 行：源码版本、命令、结果、证据目录、未覆盖范围。feature_matrix.json 只记各阶段状态，不复制报告。

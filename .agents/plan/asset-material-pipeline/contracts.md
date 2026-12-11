# 资产与材质闭环架构契约

状态：2026-11-13 已获用户批准，作为本线唯一架构权威。理由见 [决定](decisions/README.md)，执行顺序见 [计划](plan.md)。
本文件定义资产、导入、材质、预制体与打包的规则。与之冲突的旧计划、旧代码约定与旧检查点一律以本文件为准。

## 1. 名词

| 名词 | 含义 |
| --- | --- |
| 资产 | 有 UUID 的东西。分源资产、原生资产、子资产三类 |
| 源资产 | 外部工具产出、要经导入器处理的文件：.gltf .glb .obj .dae .fbx .png .jpg .tga 等 |
| 原生资产 | 引擎自己的 JSON 文档：材质、场景、预制体，以及 UI、tileset、精灵动画集等凡被 AssetRef 引用的文档类型。UUID 写在文档头 |
| 子资产 | 源资产内部的对象：网格、蒙皮、动画、材质、内嵌图片、由层级生成的预制体 |
| 侧车 | 源资产元数据（入库）：挂载所有者自有资产放 `<源文件>.ya-meta.json`，跨挂载外部资产放引用项目的 `<projectRoot>/.ya-meta/<Mount>/<rel>.ya-meta.json` |
| 产物 | 导入器为子资产生成的规范化数据，只存在 Derived 或包里 |
| Derived | 工作区根（./ya 所在目录）下的本地缓存目录，所有内容根共用一个，不入库，可随时删除并自动重建 |
| 引用 | 作者数据里指向资产的值，只认 UUID |
| 预制体 / 实例 | 节点树文档；场景通过实例引用它，再记录覆盖 |
| 包清单 | 包里的 Assets/manifest.json，把 UUID 映射到包内产物文件 |

## 2. 数据流

```
源文件 + 侧车 ──导入器(只在编辑器/工具)──▶ Derived/<uuid>/<generation>/ 产物 + manifest
原生文档(文档头带 uuid) ─────────────────────────────┐
                                                     ▼
   AssetRegistry: uuid → 记录 ──▶ 产物解码器(按 format) ──▶ 运行时资源
   场景/预制体引用 uuid ──▶ 依赖索引 ──闭包──▶ 打包：产物 + Assets/manifest.json
```

导入层之上的所有代码只按 UUID 取子资产，不知道背后是 GLB、PNG 还是将来的 cooked 格式。

## 3. 身份

- 每个资产与子资产各有一个 UUID：128 位随机（RFC 4122 v4），文本形式为 36 个小写字符 8-4-4-4-12。只接受这一种文本，大写或无连字符一律拒绝。
- 源资产的 UUID 在侧车里，子资产的 UUID 在其所属源资产的侧车里，原生资产的 UUID 在自己的文档头。不生成第二个侧车，不按子资产拆文件。
- 路径只是资产的当前位置。移动或改名不改 UUID，也不改写任何引用者。
- 引擎内建资产（基础几何体、默认材质、缺失纹理）用代码里声明的固定 UUID，登记为无文件记录，产物格式为 builtin。
- 判据：凡被 AssetRef<T> 字段引用的文件都是资产，包括 Lua 脚本（源资产，侧车 type 为 lua，没有 settings）。只被路径字面量读取的文件不是资产、没有 UUID：glTF 的 .bin、Lua require 的模块、shader、字体。它们仍按路径经 VFS 读取。
- 项目配置与脚本里写的路径字符串（如 defaultScene、scene.load）按路径查到 UUID。改名会让这些路径失效，ya asset mv 必须列出扫描到的路径引用者。

## 4. 文件格式

所有 JSON 由 Core 严格解析：重复键、未知键、类型错误都失败。写出时 2 空格缩进，对象键按字典序，经 Core 原子替换写盘。

### 4.1 引用

```json
{"uuid": "6f1c0a52-3d1e-4b7a-9c2e-1f0a5b3c7d9e", "hint": "ProjectContent://Characters/hero.glb#Material/Skin"}
```

- 空引用写成 {}。有 hint 没有 uuid 是错误。旧的 {"path": ...} 没有读法，直接失败。
- 解析只认 uuid。hint 是给人和 agent 看的位置提示，非空引用落盘时必须带可读 hint：普通资产为规范挂载路径（如 `ProjectContent://Materials/LitShared.ya.material.json`），源资产子资产为 `<源挂载路径>#<Kind>/<Name>`（如 `Engine://Content/Assets/backpack/backpack.obj#Mesh/Body`），无文件引擎内建资产为 `Builtin://<Kind>/<Name>`（如 `Builtin://Mesh/Cube`）。加载时只在 uuid 查不到时进入错误信息；永远不按 hint 解析，也不因 hint 过期报错。
- C++ 侧 AssetRef<T> 只持有 AssetId 和 hint 字符串，不持有路径、句柄或运行状态。Resource 层解析时检查记录的 kind 与 T 一致，不一致即错误。

### 4.2 侧车

```json
{
  "type": "gltf",
  "version": 1,
  "uuid": "6f1c0a52-3d1e-4b7a-9c2e-1f0a5b3c7d9e",
  "settings": {},
  "subassets": {
    "Animation/Run": "c37d…",
    "Material/Skin": "b2c9…",
    "Mesh/Body": "a14e…",
    "Prefab": "9e02…",
    "Texture/Emissive": "d4f0…"
  },
  "retired": {"Mesh/OldSword": "77aa…"},
  "remap": {"Material/Skin": {"uuid": "e5a1…", "hint": "Content/Materials/HeroSkin.ya.material.json"}}
}
```

- 侧车位置按资产归属分两类（均入库）：
  - **自有资产**（位于挂载所有者的内容根内，如项目的 `ProjectContent://` 或引擎发行内置 `Engine://Content/`）：侧车就在源文件旁 `<源文件路径>.ya-meta.json`，保存权威 `uuid`、`settings`、`subassets`、`retired`、`remap`。
  - **不在内容目录中的外部资产**（只读子模块如 `Engine://ThirdParty/...`、插件挂载，或项目对 `Engine://Content/...` 的项目级导入设置覆盖）：侧车写在引用项目的 `<projectRoot>/.ya-meta/<Mount>/<rel>.ya-meta.json`（即 `Project://.ya-meta/<Mount>/<rel>.ya-meta.json`）。若上游已有旁侧车（如 `Engine://Content/`），沿用上游权威 `uuid`，只存项目 `overrides`（稀疏变更键）与 `basedOn`（上游摘要，失效报 `UpstreamChanged` 警告）；若上游无旁侧车（如第三方只读子模块），由该项目侧车直接承载项目内 `uuid` 与完整导入元数据，无需把外部资产拷贝进 `Content/`。
- `type` 是导入器类型，由已有 producer 后缀注册表决定；`settings` 归导入器所有者的 schema，`AssetMeta` 与通用 codec 只把它当不透明 JSON。
- `subassets` 把子资产标签映射到 UUID；`retired` 保存重新导入后消失的标签，UUID 不复用；`remap` 把导入的子资产替换为另一个资产，v1 只允许 `Material` 标签。
- `Engine/Saved` 等运行期生成目录里的文件不能被引用。源文件可以被 gitignore（如下载的性能素材），侧车仍然入库；这种源文件缺失时 `check` 只报警告。

### 4.3 原生文档头与材质槽

材质、场景、预制体文档顶层带 `"type"`、`"version"`、`"uuid"`，其余字段归各自格式。可复用材质文档（`.ya.material.json`）与组件原地材质（`FInPlaceMaterial`）共用同一套强类型 `YA_REFLECT` 参数结构体实例与扁平稀疏字段表示（不包额外 `"values"` 层，运行期禁止用 `nlohmann::json` 充当参数存储）：

```json
{"type": "material", "version": 1, "uuid": "e5a1…", "family": "pbr", "roughness": 0.6}
```

`family` 唯一决定反射参数结构体 schema（保留键 `type/version/uuid/family/parent` 不得作为参数字段名）。没有 `parent` 时，缺省字段取反射结构体默认值；可选的 `"parent"` 引用另一个材质资产时，仅写出覆盖字段，生效值按顶层反射字段覆盖 `parent`（纹理槽整体替换），跨 `family` 或成环为错误。

**双子结构材质槽（`FMaterialSlot`，见 [D10](decisions/D10-inplace-and-asset-materials.md)）**：`FMaterialSlot` 同时持有 `MaterialAssetRef asset` 与 `FInPlaceMaterial inPlace` 两个子结构（`asset` 非空时优先驱动渲染并共享同一 `Material*` 合批；`asset` 为空时由 `inPlace` 驱动；皆空写 `{}` 走 fallback 绘制桶）：

```json
{"asset": {"uuid": "e5a1…", "hint": "ProjectContent://Materials/LitShared.ya.material.json"}}
{"inPlace": {"family": "pbr", "albedo": [0.5, 0.0, 0.0], "metallic": 0.5, "roughness": 0.67}}
```

### 4.4 子资产标签

- 语法 <Kind>/<Name>。Kind 取 Mesh、Skin、Material、Texture、Animation；预制体子资产只有一个，标签固定为 Prefab。
- Name 取源文件里的名字，其中的 /、#、~ 换成 _。同一 Kind 内重名，第一个保持原名，其后按源中出现顺序依次加 ~2、~3。没有名字时用 ~<该 Kind 内的源顺序>，例如 Mesh/~0。hint 里路径与标签之间用第一个 # 分隔。
- 预制体内部节点不是子资产。节点 id 是从根开始、用 / 连接的节点名路径（各段同样替换 /、处理重名）。

### 4.5 Derived 布局

```
Derived/<资产uuid>/current.json            {"buildKey": "sha256:…", "generation": "<buildKey 前 16 位>"}
Derived/<资产uuid>/<generation>/manifest.json
Derived/<资产uuid>/<generation>/model.glb、<label>.png、<label>.material.json、prefab.json
```

manifest 的结构：

```json
{"type": "import-products", "version": 1, "asset": "<uuid>", "buildKey": "sha256:…",
 "inputs": [{"path": "Content/hero.gltf", "sha256": "…"}, {"path": "Content/hero.bin", "sha256": "…"}],
 "products": {"a14e…": {"label": "Mesh/Body", "kind": "Mesh", "format": "glb-v1", "file": "model.glb", "entry": 0}}}
```

- buildKey 对规范 JSON 取 SHA-256，内容包括：导入器类型、代码里的导入器版本常量、settings、subassets、remap、全部输入文件摘要，以及源中外部 URI 到纹理资产 UUID 的映射。
- generation 目录写完后不再修改。发布新结果的唯一方式是用 Core 原子替换写 current.json。同一资产的导入在进程间用 ProcessLock 串行。
- 每个资产只保留当前与上一个 generation，更旧的由下一次导入删除。
- Derived 与任何 lock 文件都不入库，CI 不检查它们。

### 4.6 产物格式 v1

| format | 内容 | entry |
| --- | --- | --- |
| glb-v1 | 规范化 GLB：节点、网格、蒙皮、动画、accessor。删除 materials、textures、images、samplers 与 primitive.material；节点 name 写成节点 id | 网格 / 蒙皮 / 动画在该 GLB 内的索引 |
| image-v1 | PNG 或 JPEG 原字节，不重编码。外部图片资产直接用源文件，file 写 @source | 无 |
| material-v1 | 与 .ya.material.json 完全相同的文档，纹理引用为 UUID | 无 |
| prefab-v1 | 与 .prefab.json 完全相同的文档，引用为 UUID | 无 |
| native-v1 | 原生文档原文（场景、材质、预制体、UI 等），开发态 file 写 @source | 无 |
| raw-v1 | 源文件原字节（Lua 脚本等），开发态 file 写 @source | 无 |
| builtin | 引擎内建，由代码生成 | 内建名 |

网格第 i 个 primitive 对应 MeshRenderer.materials[i]。glTF 与引擎同为右手 Y 向上，不做坐标转换；OBJ、DAE、FBX 由 assimp 转换到 glTF 约定。

### 4.7 预制体文档

```json
{"type": "prefab", "version": 1, "uuid": "9e02…", "root": "Root",
 "nodes": [{"id": "Root", "name": "Root", "parent": null, "components": {"TransformComponent": {}}},
           {"id": "Root/Body", "name": "Body", "parent": "Root",
            "components": {"MeshRendererComponent": {"mesh": {"uuid": "a14e…"}, "materials": [{"uuid": "b2c9…"}]}}}]}
```

导入生成的预制体与用户自建预制体是同一格式、同一加载与展开代码。v1 的预制体不能包含实例（不支持嵌套），加载时拒绝。

### 4.8 场景中的实例

```json
{"id": 1322239064819677931, "name": "Hero",
 "prefab": {"uuid": "9e02…", "hint": "Content/Characters/hero.glb#Prefab"},
 "overrides": {"Root": {"TransformComponent": {"_position": [1, 0, 5]}},
               "Root/Body": {"MeshRendererComponent": {"materials": [{"uuid": "e5a1…"}]}}},
 "addedComponents": {"Root": {"RigidBodyComponent": {}}},
 "removedNodes": ["Root/Sword"],
 "children": [{"id": 77, "name": "Lamp", "parentNode": "Root/Hand", "components": {}}]}
```

- 实例实体对应预制体根节点，根节点的 TransformComponent 总是写进 overrides。
- 覆盖的单位是“节点 id + 组件类型 + 组件顶层反射字段”，值是整个字段，数组整体替换，不写下标路径。
- 覆盖是否存在单独记录，与值是否等于预制体默认值无关。编辑器 Inspector 编辑实例节点的字段时标记存在；Revert 删除存在。运行期脚本的修改不标记、不保存。
- 加载时把实例展开成普通实体，再套用覆盖、添加的组件和子实体。展开出的实体带运行期 PrefabNodeComponent（实例根、节点 id），不序列化。
- 预制体变化（含重新导入）后整体重新展开并重新套用。对不上节点、组件或字段的覆盖保留在实例里原样保存，并在编辑器里列为未解析，不丢弃。

### 4.9 包清单

```json
{"type": "package-assets", "version": 1,
 "assets": {"a14e…": {"kind": "Mesh", "format": "glb-v1", "file": "Assets/3f/3f9c…e1.glb", "entry": 0},
            "0b7d…": {"kind": "Scene", "format": "native-v1", "file": "Assets/8a/8a01…77.json", "path": "Content/Scenes/A.scene.json"}}}
```

@source 只在开发态出现；打包时把对应文件复制进包，file 改写为包内路径。包内文件按内容 SHA-256 命名并去重。path 只给顶层原生文档与源资产，供按路径查找。包里没有源文件、侧车与 Derived。

## 5. 职责归属

| 层 | 拥有 | 不允许 |
| --- | --- | --- |
| Core | AssetId、AssetRef<T>、严格 JSON、文件原子替换、ProcessLock、VFS | 认识资产 kind 或格式 |
| Resource/Core | AssetMeta 通用侧车、AssetRegistry（uuid 记录、扫描、诊断）、按 uuid 的依赖索引、导入器接口与注册表、Derived 缓存、产物解码器注册表 | 枚举具体导入设置或材质 family |
| Resource/Loader | glTF 解码与导入、规范 GLB 写出、图片导入、各 format 解码器 | 被运行时链接 assimp |
| Resource/Import（新 target） | 基于 assimp 的 OBJ/DAE/FBX 导入 | 被 YARuntime 或 Web 构建链接 |
| 材质 family | 作者 schema、默认值、校验、导入映射、GPU 编码 | 回写作者数据 |
| Scene | 预制体文档、实例组件、展开、覆盖、场景序列化 | 隐藏的托管子实体 |
| Render3D | MeshRenderer、SkinnedMeshRenderer、Animator 组件与系统、GPU 上传与帧安全退休 | 按路径或数组下标找资产 |
| GameEditor | 内容浏览器、导入设置 Inspector、移动/改名/删除/提取/重链 | 绕开 AssetRegistry 直接改文件 |
| Script/ya_tools 与 AssetCLI | ya asset 命令（`deps` / `types` 由 `AssetOperations` 提供）、打包、包清单 | 第二份格式表 |

## 6. 流程规则

### 6.1 扫描与诊断

编辑器、工具和开发态运行时启动时扫描所有内容根及项目 `<projectRoot>/.ya-meta/` 外部元数据树，读侧车与原生文档头，建立 uuid → 记录（kind、路径或“所属资产 + 标签”、导入器类型、项目覆盖）。下列情况都是错误，列出全部相关文件，相关 UUID 一律不解析，不自动挑一个：

- 两个文件声明同一 UUID。
- 侧车找不到源文件，或原生文档缺 uuid。
- 引用的 UUID 不存在，或 kind 不符。
- 声明拼写不是唯一可读形式 `Mount://rel`（`Mount:/rel` 与 `Mount:rel` 都读错位置，无挂载名则没有默认挂载可退）；报告里给出正确写法，不替调用方修。跨越嵌套挂载时只存规范形式：`Project://Content/...` 归一化成 `ProjectContent://...`。
- 拼写迁移是**原子的**：本项目没有发布版本，旧写法 `Engine:`/`Content:`/`Game:` 与任何读旧格式的分支都不保留——生产者、全部内容与脚本数据、测试断言在同一次改动里切换。判据是每个内容根 `./ya asset check` 0 error，且 `Example/**/Content/**`、`Engine/Content/**`、`Engine/Source/**` 里搜不到旧前缀（见 [D4](decisions/D4-mount-table-and-spelling.md)「原子迁移」）。
- 路径段跨平台可移植：挂载名必须是 ASCII 字母开头、其余为字母/数字/`_`/`-`；相对路径的每个非空段拒绝 `: * ? " < > |`、`0x00–0x1F` 控制字符，以及尾随空格或 `.`。构造非法 `FPath` 是 `std::invalid_argument`，解析非法拼写是 `Malformed`；`ensureSidecarFor`、`AssetOperations::move` 与扫描诊断同样拒绝，避免在 Windows 检出时产生无法访问的文件。

源文件没有侧车时：可写自有内容根内在文件旁新建侧车，不在内容目录中的外部资产在引用项目的 `<projectRoot>/.ya-meta/<Mount>/<rel>.ya-meta.json` 新建侧车并分配 UUID。打包后的运行时不扫描，只读包清单。

### 6.2 导入与重新导入

- 导入在编辑器与工具进程里同步执行。v1 不做后台导入。
- 导入器只写 Derived/<uuid>/ 与自己的侧车。
- 重新导入按标签逐字匹配旧的 subassets：匹配上的保留 UUID；新标签分配新 UUID；消失的标签移入 retired 并在导入结果里列出。不按内容、顺序或名字相似度猜测。
- 用户可用重链把某个 retired 标签的 UUID 转给一个新标签（ya asset relink 或编辑器按钮），此后引用恢复。
- remap 在生成预制体产物时生效：预制体里的材质引用直接写成替换目标的 UUID。导入的材质子资产本身仍然可用。
- glTF 引用的外部图片必须位于同一挂载根内。它本身是独立的纹理资产，有自己的侧车，多个模型共用时只加载一次。data URI 与 bufferView 里的图片是该模型的 Texture 子资产。

### 6.3 编辑器与命令行操作

- 移动与改名：源文件和侧车一起移动，第二步失败就回滚第一步，然后更新注册表路径。引用者不改写。
- 删除：先列出全部引用者并要求确认，再删除源文件与侧车。
- 提取材质：把材质产物复制为新的 .ya.material.json（新 UUID），并在源侧车 remap 里指向它。
- 在编辑器外移动文件而未带侧车，会表现为“侧车缺源文件”加“新源文件”两条诊断，不自动修复。
- 每个项目三个挂载：`Engine://` → 工作区 `Engine/`（只读）、`Project://` → 项目根、`ProjectContent://` → 项目根 `/Content/`（可写）。挂载表就是 VFS 的 map（`FMountPoint{root, order, readOnly}`），`mountProjectRoots` 一处注册，运行时、命令面与扫描同用一张表；拼写的解析与规范化只在 `VirtualFileSystem::resolveSpelling`，规范拼写是最深匹配的挂载（见 [D4](decisions/D4-mount-table-and-spelling.md)）。
- 写入权威只有一处：项目内容根由该项目的唯一活实例或离线工具写；有活实例时工具拒绝写入并指路（见 [D3](decisions/D3-command-host-and-write-authority.md)）。Engine/Content 只由离线工具写且要求无活实例。读命令不取锁，报告快照可能与活实例内存不一致。
- 声明拼写的翻译只经 Registry：`ProjectContent://Textures/x.png`、`Engine://Content/...` 经挂载表查表解析（见 [D4](decisions/D4-mount-table-and-spelling.md)）；扫描器、命令面与打包器都不自己拼路径。

### 6.4 运行时加载

AssetHandle 按 UUID 请求，查注册表记录，再按 format 交给解码器，从 Derived 或包里读产物。开发态 Derived 缺失或过期时报错并提示运行 ya asset import，运行时进程不调用导入器。纹理的 GPU 资源键为（纹理 UUID、有效导入设置）；颜色空间属于有效导入设置，材质槽只挂资产引用，不参与选择。

### 6.5 打包

根集合是项目的 defaultScene 与项目声明的场景，再加上依赖扫描找到的脚本路径字面量。闭包按 RuntimeRequired 边在 UUID 粒度展开：场景 → 预制体 → 网格、材质 → 纹理。打包前先补齐缺失或过期的 Derived。模型里没被引用的材质不进包。

### 6.6 缺失与错误

缺失或错误的资产每个 UUID 只记一次错误，并在编辑器里显示标记。缺纹理用可见的洋红棋盘格，缺网格不绘制；不得用白色纹理或默认值静默顶替。

## 7. 禁止做法

- 按 hint 或路径兜底解析；保留旧 path 字段的读法；同一事实两份存储。
- 自动生成 `.materials/` 文档、`Content/Materials/<family>_<hash>.ya.material.json` 哈希材质文件，或任何未经用户操作的原生文档（单实体材质一律用就地材质，见 [D10](decisions/D10-inplace-and-asset-materials.md)）。
- 把图片嵌进模型产物；把 Derived 或 lock 入库。
- 模糊、按序号或按相似度匹配子资产；场景里用数组下标指向网格、蒙皮或动画（如 _meshIndex、_clipIndex、_sourceModelPath）。
- 运行期生成不出现在场景数据里的托管子实体。
- 通用层枚举具体格式、导入设置或材质 family。
- 为测试在生产类里加 friend、钩子、计数器或查询。
- typedef、直接使用原始函数指针、用别名隐藏原始指针。

## 8. 范围外

以下在本架构内以后再做，不进入本线验收：后台导入、内嵌图片的单独导入设置与提取纹理（v1 一律用默认设置）、KTX2 等 GPU 压缩纹理与 cooked 格式（新增 format 与解码器即可）、嵌套预制体、预制体变体、文件系统 watcher 自动重导入、远程资产库。
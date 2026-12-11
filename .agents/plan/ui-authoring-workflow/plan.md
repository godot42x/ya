# ui-authoring-workflow

把「设计 → 实现 → 验证」的往返从**人肉翻译**改成**同一份数据的两次渲染**。

2026-11-04 立项。动因：一次关于 UI 工作流的外部讨论（编辑器 UI / 游戏 UI / 设计稿三层）里，多数建议
（语义组件层、规范注入、截图回流、token 单一真源）本项目已经具备；真正缺的是**可寻址性**与**离线出图**，
而这两条同时卡住 AI 自检、CI 回归与「设计稿即交付物」。

## 起点与已测事实

| 事实 | 证据位置 |
| --- | --- |
| 游戏 UI 是 `.yaui`＝`UIDocument` v2：`typeId + fields + behaviors + children + childSlots`，**整树序列化**，没有节点级 patch | `GUI/Widgets/UIDocument.h` |
| 节点**没有稳定 id**，只有 `fields.__base__.UIElement._name`（可改名字符串） | 同上；`Engine/Saved/GUIWorkbench/test.yaui` |
| 编辑器内已有 authoring 预览：只 layout+paint，不 tick、不派发输入；按 scene / mount 列表 / 每个文档 revision / extent 重建 | `GameEditor/UI/Viewport/EditorGameUIPreview.h` |
| 自动化查询已能拿到几何：`ui.find` / `editor.ui.find` 返回 `{id=name, type, text, rect, visible, enabled}`，rect 是逻辑点 | `GameRuntime/ScriptApiUiFind.cpp`、`EditorUiFindApi.cpp` |
| 已有 agent 侧封装：截图 + `ui.find` + 指针注入 | `Script/agent/ya_editor_ui_probe.py` |
| 离屏渲染有零件无出口：`GUIHeadlessHost` + `GUIWorkbench --headless --dump-snapshot-json` 出 structuralDigest / semanticDigest，但输入是 Workbench 场景，不是 `.yaui` | `Example/GUIWorkbench/Source/main.cpp` |
| 设计稿管线已在跑：`Design/tokens.json` 单一真源 → SVG/PNG/评审图/`.inc`，`regen.py --check` 已接进 `./ya ci` | `Design/`、`Script/ya_cli/commands.py` |
| **编辑 → 看见实测：11.0 s 构建 / 14.6 s 墙钟**（`ya-game-editor` 增量，release，8 jobs，2026-11-04）。放大器：编辑器模块是 unity build，`touch` 一个文件重编的是 `unity_8.cpp` 整块 + 一次 dylib 链接 | 本计划 `progress.md` |

## 判据（这三条，比任何工具选型都优先）

1. **可寻址**：一个节点能被稳定的键指到，改一个属性不牵动整棵树。
2. **可离线渲染**：不启动交互式编辑器，输入数据 → 出 PNG + 出结构，任何机器可跑。
3. **可比**：比较的是矩形与层级（结构），像素只是佐证；结构不可比时像素差异不可归因。

## 阶段

### UAW-0 基线补全（半小时级）

已测「改一行 → 构建完」，缺「构建完 → 看见」：测 `./ya run-editor` 到首帧的时间，两者相加才是内循环。
产出：一个数字写进 `progress.md`，作为 UAW-4 是否需要的判据（<10 s 直接改 / 10–60 s 先修热重载 / >60 s 才谈两段式）。

验收：同一个数字能被第二个人用同一条命令复现；写明 commit、构建模式、机器空闲状态。

### UAW-1 节点稳定 id + 属性路径（前提，最高优先级）

给 `.yaui` 每个节点一个**稳定、唯一、可持久化**的 id，并定义属性路径（如 `hud.minimap/anchor`）。
放哪一层需要拍板（见"待拍板"）：顶层 `id` 字段、`fields.__base__.UIElement` 里、还是独立的寻址表。

按规则 19（无 release、不做向前兼容），不写迁移工具、不留 legacy 别名，一次改干净；
当前仓库只有 1 个样例 `.yaui`（`Engine/Saved` 测试产物），迁移代价接近 0，**这个窗口值得用掉**。

验收（可证伪）：
- 两个同名节点可区分，`ui.find` 能按 id 命中唯一一个；
- 改 id 之外的字段后，id 不变；重新保存、重新加载后 id 不变；
- 复制一个子树时 id 的分配规则明确（复制必须生成新 id，且由谁生成要写死）；
- 现有 `ui.find` 的 `text` 查询行为不变（id 是新增能力，不是替换）。

### UAW-2 `ya ui render`：离线投影（HTML 为主，PNG 只是佐证）

需求已在 2026-11-04 定稿：**不开编辑器就能看到内容，并且能一眼指出是哪个节点**。后者靠 `data-node-id`
加浏览器 F12。所以主产物不是 PNG，是 **HTML 投影**。

```
ya ui render <file.yaui> --size 1920x1080 [--state hover,disabled]
             -o out/ --html out/ui.html --svg out/ui.svg
             --dump-layout out/layout.json [--check]
```

实现要点（每条都有代码依据）：

- **从 widget 树出，不从 draw item 出。** `UIFrameSnapshot` 是绘制包（`UIFrameDrawItem` 只有 rect / 颜色 /
  文本 / 纹理），**没有节点身份**；拿它做 HTML 只能得到一堆匿名 div，F12 指不出是谁。投影走 `UIElement` 树遍历，
  身份（node id / typeId / `_name`）天然可得，rect 取布局结果。
- **布局只有一个来源。** 生成的 div 一律绝对定位（left/top/width/height 来自引擎布局），**禁止**在产物里用
  flex / grid / `auto` 让它自己算——那等于第二套布局引擎，第一次改就会与引擎分叉。
- **HTML 不是像素真值。** 字体度量、九宫格、SDF 圆角、AA 都不在浏览器里复现；它负责结构、身份和"哪里错"。
  像素验收仍然只认引擎渲染（`visual-verification` 的口径不变）。
- 每个节点带 `data-node-id` / `data-type` / `data-name` / `data-rect`；产物内嵌约 40 行悬浮脚本：
  hover 描边 + 提示框，点击把 `data-node-id` 写进剪贴板与 console。**F12 是加分项，不是必需品。**

产物分工：

| 产物 | 谁看 | 判据 |
| --- | --- | --- |
| `ui.html` | 人（浏览器 + F12）、agent（选择器查询） | 节点身份与层级 |
| `layout.json` | CI / 断言 | 矩形逐字比较 |
| `ui.svg` | 设计评审（可进 `Design/` 评审图管线） | 视觉形态，不做像素判据 |
| `ui.png` | 只给人看 | **不作像素真值**，除非由引擎渲染 |

**保真分层（同一份数据，三种"一致"）**

| 档 | 内容 | 能否与引擎一致 | 怎么做 |
| --- | --- | --- | --- |
| T1 结构 | rect / 层级 / 身份 / 可见性 | **能，逐值相等** | 数值直接来自引擎布局，投影只画不排 |
| T2 观感 | 颜色、圆角、边框、线宽 | 近似（1–2 px 与混合方式有差） | CSS 近似，**不参与任何判据** |
| T3 像素 | 字体光栅、九宫格、SDF 圆角、AA | **不能**（换了渲染器） | 只有两条路：①引擎 PNG 当背景 + 透明 DOM 覆盖；②从 draw item 出 SVG，文本用字体图集切片 |

- **文本永远是最先放弃的一项**：浏览器用自己的字体与 hinting，行宽与引擎不同，会出现"HTML 里溢出、引擎里正常"的假 bug。
  所以生成物必须 `overflow:hidden`，且版面结论不能看文本、只能看矩形。
- T3 的第 ① 条几乎免费且收益最大：像素来自引擎、身份来自 DOM，两者共用同一份 rect 与 DPR，覆盖天然对齐。
- T3 的第 ② 条已有半边：`dumpUIFrameSnapshot` 已经导出每个 draw item 的 pos / size / color / clip / text / uv / 顶点色
  （`UIFrameSnapshotDump.cpp`），**缺的只有 owner 身份与纹理引用**；给 draw item 加一个 `ownerIndex`（uint32，指向并行数组）
  比加字符串安全，也和快照"不可变包"的定位一致。

**载体：引擎出清单，前端只消费**

```
render-manifest.json   { size, dpr, backdrop?, nodes:[ {id, type, name, rect, style, text, children} ] }
   ├─ ui.html            自包含单文件（内联 manifest + 约 40 行脚本）：默认产物，零依赖、可离线、可进 CI
   └─ Tools/ui-inspector 可选 Vite+React 查看器：多状态矩阵、两份 manifest 的 diff、节点树、点击复制 id
```

- **布局信息必须显式落在 DOM 上**：`data-rect="x,y,w,h"` 是判据（与 `layout.json` 逐值相等），`style` 只是绘制。
  比对时读 `data-rect`，**不读** `getBoundingClientRect()`——后者受 DPR 与缩放取整影响，会让"相等"变成"差 1px"。
- **React 只做查看器的界面，不做布局**：在 React/CSS 里写 flex/grid 就等于有了第二个布局引擎，
  与「生成物禁止 flex/grid」是同一条纪律。
- 清单先行：C++ 只负责写 JSON（`dumpUIFrameSnapshot` 已是先例），查看器可换、可由 agent 写、可离线分发。
  如果将来要 React，替换的是消费者，不是引擎。

验收：
- HTML 里每个节点的 `data-node-id` 与 `layout.json` 的键一一对应；
- 同一输入连跑两次，`layout.json` 逐字相同；跨机只比结构，不比像素；
- 不联网、不需登录即可打开；
- 从浏览器点一个节点，能凭 id 在 `.yaui` 里唯一定位（`grep` 即可）。

### UAW-3 schema / validator / golden 样例

`UITypeRegistry` 已经是权威类型表（稳定 typeId + 模块 lease），把它导出成机器可读 schema 不是新建机制。
配 3 个 golden `.yaui`（最小面板 / 列表 / 带状态的多态件）与一个 validator，再写一段 skill 引用。

这一项的性价比最高：AI 缺的不是设计能力，是**你的字段名**。没有 schema 时它靠猜，猜错的成本是整轮返工。

验收：未知字段被拒并给出可用字段名；3 个 golden 全过；skill 里能点到它。

### UAW-4 编辑器 UI 内循环（先量后定）

判据来自 UAW-0 的数。若合计 >10 s：
- 首选**热重载**（retained 模式 + 已有 `WidgetTree` tick 与 style 失效粒度），而不是引入中间格式；
- 次选"只加载目标面板"的空跑路径，绕开编辑器全量初始化；
- 目标：layout 改动 → 屏幕可见 p95 < 2 s。

若合计 <10 s：**本阶段直接关闭**，把精力全部放到 UAW-1/2/3。

### UAW-5 tokens 驱动 `.yaui` 默认值

`Design/tokens.json` 现在只生成编辑器 chrome 的 `.inc`；游戏 UI 的颜色/间距是字段字面值，第二份真相正在长。
让 token 同时产出 `.yaui` 的默认字段值（或一份 `ui.tokens.json` 供其引用），并进同一个 `--check`。

验收：改一个 token 能让 `.inc` 与 `.yaui` 同时变化；两边不一致时 `--check` 红。

### UAW-6 外部画布工具的位置（附调研结论，不新增机制）

结论先行：**Figma / Penpot / FigCraft 的位置是"矢量资产 + 评审参考"，不是 UI 结构源。**
理由不是"导不出来"，是它们没有语义层：绑定、条件可见、数据源、undo、diff 都不在画布里。

若要接，必须先满足「进 `Design/ --check` 管线」的三条：**headless 导出、跨机渲染确定、导出脚本入库**。

| | Figma | Penpot | FigCraft（`storytold/figcraft`） |
| --- | --- | --- | --- |
| 形态 | 闭源云 | 开源、可自托管 | 开源 Rust 桌面应用，Apache-2.0 |
| 自动化 | Plugin API | Plugin API | `figcraft-cli`：inspect / export / convert / render / 命令脚本 / MCP |
| CI 确定性 | 差（云、字体、版本漂移） | 中 | 有 `--no-system-fonts`，文档明写为"每台机器一致，例如 CI" |
| 状态 | 成熟 | 中 | 早期（CLI 文档自列多项未完成 RFC 条目）→ 只能作**实验**，钉 release/commit |

落地动作只有一条（且是选做）：评审图/示意图可试 FigCraft，产物 SVG 进 `Design/mock/`，导出脚本入库并进 `--check`。
**不接入 UI 结构**。

## 边界（不碰）

- 不换 GUI 运行时；不引入 RmlUi / Noesis / Coherent 一类第三方 UI 框架（沿用 2026-11-03 的定位）。
- 不为编辑器 UI 造第二套数据格式；C++ DSL 仍是它的结构源。
- 不用 SVG 当运行时布局（`svg-design-review` 已写死）。
- 不把 `.yaui` 改成"可运行时热编译的脚本"——那是 `game-ui-script-framework` 的领域。
- 不动 `EditorGameUIPreview` 的 authoring 语义（不 tick、不派发输入），它是"预览不是第二个运行时"的边界。

## 被否决的方向

| 方案 | 理由 |
| --- | --- |
| JSX/TSX + HTML 作为中间格式 | 它唯一的净收益是亚秒反馈；游戏 UI 已是热预览（0 编译），编辑器 UI 只差热重载。额外代价是 Slate slot 与 flexbox 不同构，布局数值不可迁移，翻译等于重写；而且第二轮翻译产出的东西没有验证工具能查 |
| 把 Figma / Penpot 的文档当源 | 无语义层 + 进不了 `--check`（云、字体、版本都漂）；只能当参考 |
| 用画布工具替代设计稿评审 | 评审要的是"改之前形态对不对"的可标注稿子，`svg-design-review` 的 token→SVG→评审图链路已覆盖，且可 diff、可断言几何 |
| 先做画布双视图再加 id | 顺序反了：没有 id 与 patch，画布改完落不回文本，diff 全废，冲突无法合并 |

## 风险

- **unity build 放大**：编辑器模块一个文件改动重编一整块；UAW-4 的任何"只改一处应该很快"的直觉都不成立，必须量。
- **跨机确定性**：PNG 与字体光栅跨机不可比（`visual-verification` 已记录同一夹具两台机器 md5 不同），UAW-2 的机器判据必须是 `layout.json`，不是像素。
- **与既有线重叠**：`gui-dynamic`（`UIDocument::instantiate` + 模板 + 虚拟化，未开工）会直接吃 UAW-1 的 id；`gui-convergence` GC6/GC9（Scene 视口 Game UI 预览、Interactive Preview）与 UAW-2 相邻。开工前先对齐，不要各做一套。
- **样例太少**：仓库只有 1 个 `.yaui`，格式决策没有真实内容压力测试；UAW-1 的 id 规则要用 UAW-3 的 golden 反向验证。

## 已定（2026-11-04）

1. **id 放文档信封层**（`UIDocument` 的 `id`，与 `typeId` 同级），**不进 `fields.__base__`**。
   依据：`instantiate()` 会复制 `fields`，同一文档多挂载会产生重复 id；几何已被明文禁止进 `fields`
   （`fromJson` 直接报错）、`_typeId` 也是非反射成员——"身份属于信封、字段属于 widget"这条缝代码里已经有。
   实例侧用非反射成员 `_authoringId` 承接（模仿 `_typeId`）；`ui.find` **新增** `nodeId` 字段，不改 `id` 的既有含义。
2. **id 用 UUIDv7**。理由：多会话并行 + git 分支是常态，文档内单调计数在"两个分支各加一个节点"时必然重号，
   而且是**静默**重号（不报错，只会在 patch / undo 时改错节点）。UUIDv7 时间有序，粘贴、跨文档移动、合并都不需 remap。
   代价：26 字符、每个节点一行 diff 噪声，接受。
3. **交付形态**：native program（`Engine/Programs/`，链 `ya-gui-closure` + `GUIHeadlessHost`），
   `./ya ui render` 只做转发；编辑器侧继续用 `EditorGameUIPreview` 的 authoring 语义，但 layout dump 共用同一入口——
   一份实现，三个消费者（CLI / CI / 编辑器）。
4. **多会话并行**：本线由独立会话推进，不存在"插队"问题；用 `ya_worktree` 槽位协调构建资源。
   并行也正是第 2 条必须用 UUID 而不是计数器（同文档跨分支合并。`ya ui reid` 之类的工具因此不需要写）的原因；计数器方案见下方「被否决」。

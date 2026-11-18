# oldmain feature 找回清单

## 限定区间：`f9e37ac..agent/uaw2`（23 commits，2026-11-13）

这段不是编辑器面板，而是 **UI 设计工具链 + 离屏渲染闭环**。合并提交后按 feature 看：

| feature | 提交 | 内容 | main 现状 |
| --- | --- | --- | --- |
| 静态设计工具 | `0fab21907` | `Script/ui-design`：静态 HTML 设计页、组件词汇、无客户端运行时 | **已有**（`82ff131da` 已吸收） |
| 语义 IR + 双渲染器 | `376a441a5`、`5a2022aa6` | 一份 IR；`render-html.ts` 出 HTML、`adapters/ya-yaui` 出 `.yaui`；border-box/overlay 对齐 | **已有** |
| `.yaui` 适配器 | `bd3269367`、`2dfbda928`、`7352a2a02`、`b412a087e` | 组件树 → `.yaui`；按设计逐节点修结构/间距/尺寸 | **已有** |
| `.yaui` 布局 manifest | `5b63c04d2` | `ya-ui-render` 把 `.yaui` 投影为布局 manifest | **已有**（main UIRender） |
| `.yaui` → HTML 视图 | `5b63c04d2` | `Script/ya_ui_to_html.py`：manifest 每个节点一个绝对定位 div，供 F12 定位 | **已补**（`8d607da15`） |
| 绘制投影工具 | `2e4174b3e` | `ya_paint_to_html.py` / `--paint-dump`：画出来什么，不只是落到哪 | **已有** |
| 设计稿/引擎并排 | `b57ced4fa` | `Script/ya_ui_compare.py`：设计页截图与引擎帧并排 | **已有** |
| IR 对齐校验 | `376a441a5` | `Script/ya_ir_parity.py`：HTML 与引擎 rect 逐节点比较 | **已有** |
| 无窗口 Vulkan | `bcc64e245` | 设备接受没有窗口的启动 surface | **已有**（`7a7476bd5` 已吸收） |
| 无窗口 UI 出图 | `d05e3fa5d`、`4cef5b938`、`44b17de04` | `UIRender --gpu-shot`；真实字体栈；文本 fit、进程干净退出 | **已有** |
| UI 快照录制归 Compose | `a4a880ebb`、`9d4d3b6b6` | `GUISnapshotRecord` 从 Host 移到 Compose，录制到 surface 而非 window | **已有** |
| GUIWorkbench 挂 `.yaui` 文档 | `512469b59` | `--document` 挂载文档；`--dump-tree` 导出布局事实 | **已有** |
| 编辑器主题进 GUI Tooling | `80f55e268` | `EditorTheme.h` 移入 `GUI/Tooling`，所有编辑器 include 切换；配套 `EditorThemeTokens.inc` | **已补**（`87cb8cc7a`，保留 main 现有值） |
| EditorTheme token 生成链 | `80f55e268` | `Design/gen_editor_theme.py`、`check_token_wiring.py`、`tokens.json` → `EditorThemeTokens.inc` + `--check` | **已补**（`87cb8cc7a`，13 个常量均有读者） |
| 2DRpg 设计语言/板子 | `77a73d7c4`、`d555b9919` | 对话三态 mock、daylight 板子、tokens、生成器 | **已有**（main `Example/2DRpgPrototype/Design` 9 个源文件；缺生成的 `board/index.html`，非源） |
| 生成像素不入历史 | `a169d8078` | 设计 PNG 产物 gitignore | **已有**（`.gitignore` 已随工具链进入） |
| 方向/闭环文档 | `942ec42f2`、`06efb710b` | 一套词汇/多个消费者/每层一个真源；闭环与首两处差异 | **已有**（`direction.md` 已入 main） |

**结论：这个区间 main 实际只缺 2 项 feature，均已在 `feat/ui-substrate` 补回：**
1. `Script/ya_ui_to_html.py`（布局 manifest → 可定位 HTML 视图）：`8d607da15`；
2. 编辑器主题下沉 `GUI/Tooling` + `EditorThemeTokens.inc` 生成链（含 `gen_editor_theme.py` / `check_token_wiring.py`、include 路径切换）：`87cb8cc7a`。

其余 23 个提交的能力已由 main 的 `82ff131da`（设计工具/适配器）与 `7a7476bd5`（无窗口 UI 快照/UIRender）吸收。

---

基线：oldmain `99298b738`（相对 main `ac653763d` 有 844 个提交）；`agent/uaw2` = oldmain + 34 个提交。
oldmain-only 共 1050 个文件（302 个 Engine/Source、142 个 Engine/Test），但**不等于 1050 个 feature**：
其中大量是同一能力的重构文件、测试、示例与计划文档。

## 总判断

- main 已有全部 17 个编辑器 tab 模块；oldmain-only 的 GameEditor 文件只有 3 个能力（EditorLocalization、
  EditorComponentUndo、EditorUiFindApi）及其头文件与 `EditorThemeTokens.inc`。
- 所以编辑器整体重构要找回的不是“Inspector 等面板文件”，而是**横向 feature**；
  非 UI 的渲染/RHI/Resource/平台能力是另一条独立收敛线，不能丢，但不阻塞编辑器设计。

## A. 已找回（本分支 `feat/ui-substrate`）

| feature | 内容 | 证据 |
| --- | --- | --- |
| Core 运行时本地化 | 语言表、回退链、语言切换事件、`{N}` 替换 | `dc41039f6`，LocalizationManagerTest 9 用例 |
| GUI LocalizedText | key+args → Reactive，语言切换就地刷新；`text().localize()` | `18f2c781a`，LocalizedTextTest 5 用例 |
| EditorLocalization | 编辑器 chrome 本地化表 `editor.zh.json` | `d0a07e9a6` |
| 跨模块 RTTI | `UICanvasPanel` / `FDockHideTabBarAffordance` key function | `47e9caa18` |
| `ui.find` 引擎侧 | `UiWidgetSearch` 按名称/文本查控件、返回 rect/visible/enabled | `d9d5186e2`，5 用例 |

## B. 编辑器 UI feature（待找回）

| feature | oldmain 依据 / 具体内容 | main 现状 |
| --- | --- | --- |
| 组件增删 undo | `EditorComponentUndo`：按反射快照组件配置，移除可逆；多选算一个命令 | **缺失**；6 个 `game-editor` 提交围绕 undo/Inspector |
| `editor.ui.find` | `EditorUiFindApi`：按窗口解析编辑器 chrome 树，返回 widget 匹配 | **缺失**（引擎侧 `UiWidgetSearch` 已补，编辑器 API 未接） |
| EditorTheme token 生成链 | `Design/tokens.json` → `EditorThemeTokens.inc` + `gen_editor_theme.py`；`--check` 防漂移 | **已补**（`87cb8cc7a`） |
| 编辑器本地化 P1–P3 | 静态 chrome → live chrome 刷新（不重建）→ 设置页语言切换 + 面板内容 | **仅 foundation**；P1–P3 未接 |
| 换行布局 | `UIWrapLayout` / `WrapPanel`；Debug 面板依赖 | **缺失** |
| 文本截断/命中 | `TextOverflow`（ellipsis，只改绘制不改值）、`UIGeometry::pointInRect` | **缺失** |
| Editor Debug 面板 | 4 个 channel switch、mesh normal 控件、每级 cascade/每盏灯独立 debug view、按图像缓存预览、tile 卡片留 combo 空间 | **部分/缺失**；7 个 `editor/debug` 提交 |
| Editor Render 设置 | SSR 设置进运行设置面板、Fog/SSAO/AA（TAA/FXAA）、debug normals 入口 | **部分/缺失**；3 个 `editor/render` 提交 |
| Asset Inspector 音频试听 | 音频预览、项目切换停止播放、头文件声明 | **缺失**；2 个 `editor/audio` 提交 |
| Content Browser tile 身份 | tile 名随 entry 重建，不拿格子当身份 | **缺失/需核对**；1 个 `game-editor` 提交 |
| 菜单 ActionMap | 菜单动作按调用期解析 ActionMap，去掉控件自引用环 | **缺失**；1 个 `editor` 提交 |
| 编辑器自动化 | wheel injection、raw control calls、editor ui probe、widgettree smoke | **部分**；integration 脚本未迁 |

## C. 非 UI 存量（独立 track，必须保留）

| feature | oldmain 依据 | main 现状 |
| --- | --- | --- |
| Tray 宿主/菜单栏应用 | `GUI/Host/Tray/*`、`CocoaEventPump`、PopupSurface、服务目录+设置页；TrayMonitor/TraySmoke 示例 | **缺失**；37 个 `gui/tray` 提交 |
| 打包/发布 | package manifest、mounts、依赖图裁剪、web package、包内容校验；`Script/ya_tools/package` | **部分/缺失**；main 只有 xmake/package 片段 |
| Render3D 管线 | TAA、FXAA、SSR、Fog、DisplayComposer、RenderPipelineController、DebugNormalPass、FrameRecording、CapabilityTier | **部分**；oldmain-only Render 110 个文件，main 有部分基础替代 |
| 材质/网格/蒙皮组件 | PBR/Phong/Unlit/Simple MaterialComponent、MaterialSurfaceState、MeshSource、Static/SkinnedMesh、SceneSkinningGraph/Resource | **部分**；需按能力核对 |
| 高级阴影 | point/spot/CSM、PCF、shadow cache、bias 契约、每级 cascade 调试 | **部分**；31 个 `shadow` 提交 |
| GL 后端 | oldmain `RHI/Backend/GL` 35 个文件、27 个 `rhi/gl` 提交，完整 GL 设备/管线/描述符/交换链 | **缺失**；main 只有历史 `Backend/OpenGL` 源码，不参与构建 |
| Wasm/Web 运行时 | wasm 构建、插件静态链接、WebGL2 2D 路径、browser harness、web package/run | **缺失/部分**；11 个 `wasm` + 9 个 `web` 提交 |
| 模型/资产导入 | glTF、Assimp、KTX2 transcode、AssetIndex/Address/DependencyScanner、ModelImporterRegistry、SkeletonImport | **缺失/部分**；oldmain-only Resource 40 个文件 |
| Prefab/场景序列化 | PrefabInstantiation、PrefabInstanceComponent、instance override、SceneCanonicalBytes、GameMounts | **需按能力核对**；main 已有 PrefabDocument/PrefabInstance 路径，不等于 fully covered |
| Core 基础设施 | StackTrace 多后端、LogGate、ProfileRetention、多线程 TaskQueue、DocumentClasses、ScriptModules | **缺失**；18 个 oldmain-only Core 文件 |
| 网络 | IConnection/NetEndpoint/NetBackends/TcpAsioConnection/NetFactoryNone | **缺失**；8 个文件 |
| 脚本架构 | script API 元数据、Lua 注解、模块注册、反射函数自动注册、可选尾参 | **部分/缺失**；14 个 `script` 提交 |
| 2D RPG/示例内容 | 2DRpgPrototype 62 个 Content、约 60 个 automation 脚本、PerfLab/Tray 示例 | **示例资产**；不是引擎 feature，但可作为验收素材 |

## D. 测试与工具链（应随 feature 一起找回）

oldmain-only 测试：Render3D 31、Integration 30、Windowed 20、ResourceImport 8、GuiWidgets 11、GuiFramework 7；
设计/验证工具：`Design/gen_editor_theme.py`、`gen_review_sheet.py`、wasm compile probe、web frame check、
render parity/soak 脚本。少了这些，feature 找回来也没有验收网。

## 使用方式

这张表是“不能丢”的能力清单，不是重构顺序。选中某一项时，先补**能力 + 测试 + 真实启动验收**，
再按设计稿重做外观；编辑器设计板应把这些 feature 当作必须覆盖的行为，而不是重新发明。

## 恢复批次编排（2026-11-18 起）

编辑器重设计/重构（D0/D1+）暂缓；先把本清单的 feature 按 1–10 commit 的批次恢复。

规则：
- 每批先做 fuzz/对抗 review：拿 oldmain 实现与当前 `main` 对照，列出隐含依赖、语义分叉、测试空洞。
- 差异过大时**不 cherry-pick**，按当前目录/类型重写；能复用 current 的扩展点就复用。
- 每批必须带能力测试 + 真实启动/场景验收后再合；不把生成物或临时脚手架入库。

候选顺序（先小后大；编辑器横向能力优先，非 UI 走独立 track）：

| 批次 | 内容 | oldmain 依据 | 备注 |
| --- | --- | --- | --- |
| R1 | 组件增删 undo | oldmain 组件增删 undo 提交 | 基于当前 `EditorComponentOps` 重写；6 个 oldmain 提交围绕 undo/Inspector |
| R2 | `editor.ui.find` + editor window tree resolver | `EditorUiFindApi` | 引擎侧 `UiWidgetSearch` 已在 main；已补窗口树 resolver 并接入 EditorModule |
| R3 | `UIWrapLayout`/`WrapPanel` + `TextOverflow`/`UIGeometry` | oldmain WrapPanel/TextOverflow 系列提交 | 通用 UI 能力，当前 main 缺失 |
| R4 | Editor Debug 面板 | 7 个 `editor/debug` 提交 | channel switch、debug images、按图像缓存预览 |
| R5 | Render 设置 / audio preview / content browser tile identity / ActionMap / automation | 对应 `editor/render`、`editor/audio` 等提交 | 逐项拆批 |
| R6+ | 非 UI：Tray / Package / Render3D / Shadow / GL / Wasm / Resource / Prefab / Core / Network / Script | 见 C 表 | 独立 track，不阻塞编辑器批次 |

R1 的审查结论与重写边界见 [editor-component-undo-fuzz-2026-11-18.md](../review/editor-component-undo-fuzz-2026-11-18.md)。


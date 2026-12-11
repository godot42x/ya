---
name: gui-framework
description: YA GUI 框架（WidgetTree / 控件 / layout / Render2D pass slot / host 诊断）的模块地图与稳定契约。
---

## 适用场景

- 在 `Engine/Source/Framework/GUI/` 内改控件、布局、事件、快照、合成
- 开发 GUIWorkbench demo / GameEditor chrome
- 排查 GUI 渲染、布局、生命周期问题（GPU 资源 teardown、pass slot、clip/scissor）


## 计划与提交门禁

- GUI 迁移按用户指定的 feature/tab 闭环推进；不得用 registry、placeholder、纯拆文件或仅补 contract 文档冒充 feature migration。
- 实现 checkpoint 围绕可验证的架构目标，相关测试与 plan/progress 随实现收敛；独立设计或文档修正可单独交付。说明未完成项，不以提交数量判断进度。
- `EditorSurface`、`UICompoundWidget`、WidgetTree 和 DSL 的边界若尚未验证，不得继续向宿主文件堆实现；先停下来做边界审计。


## 模块地图

```text
Framework/GUI/
  Runtime/Widgets/    ya-gui-widgets     UIElement / WidgetTree / UIFrameSnapshot / 控件
                                         （Layout / Binding / Declarative 编进本 target）
  Runtime/Compose/    ya-gui-compose     共享 2D 合成 pass（UIFrameSnapshot -> Render2D）
  Tooling/            ya-gui-tooling     WorkbenchSurface / Workspace（工具 UI 外壳，demo 无关）
  Host/               ya-gui-host        standalone 宿主：SDL 窗口、Vulkan、帧循环、automation
Framework/Render/                        ya-render-2d / ya-render-resources（Font/glyph、Render2D）
Framework/App/Kernel  ya-app-kernel      唯一 while-loop；GUI 与 GameRuntime 共用
Example/GUIWorkbench/                    Feature Gallery（FWorkbenchSurface 分组 rail：
                                         Diagnostics/Controls/Layout/Paint/Text/Style/
                                         Overlays/Interaction/Data/Composition）
Applications/GameRuntime                 ya::App 产品壳（scene / RenderRuntime / modules）
Applications/GameEditor                  EditorModule + EditorWindowRegistry / EditorWindowSession
                                         （session 持有 EditorSurface；不是独立主循环）
```

`ya-gui-framework` 是聚合 meta target（widgets+compose+tooling 等），**不含** host。
GUI 测试只链 GUI closure（`ya-gui-closure-test` 不依赖 Scene/ECS/Render3D/Editor）。
standalone GUI 可执行文件显式链 `ya-gui-host`。

不要合并 `GUIWindowHost` 与 `ya::App` 的 present / 输入栈：Workbench 必须保持 GUI
closure；Editor 必须吃 3D viewport + swapchain。结构整理优先让 `EditorSurface`
成为可阅读 orchestrator，而不是再造一条产品宿主。


## 责任规则（不按目录搬文件）

划分按责任。禁止用物理搬家冒充边界收口。

1. `GUI/Window` 不 include GameEditor，**也不出现 `FDockContext` / DockPlacement 类型**。`IGUIWindowCoordinator` 只做 create/destroy/find session。Native dock placement 是 Host 适配器 `realizeNativeDockPlacement(coordinator, dock, …)`（`GUIDockNativePlacement.h`），不是 coordinator 方法。
2. `GUI/Docking` 只做通用 Tab/Dock/Layout/Drag transaction；要 OS 窗就调 `createSession`，自己不 `IRender::create`。
3. `GameEditor/Shell` 只编排 Surface / WindowRegistry / WindowLayout。
4. `GameEditor/Tabs` 只做 tab 内容。
5. `GameEditor/Docking` 只做 editor placement/ownership policy 和 payload。
6. `EditorLayer` 属于 editor runtime/domain，不是 GUI 宿主。
7. Workbench 不是 GUI Runtime 核心抽象；**EditorTheme 不得 include WorkbenchTheme**。共享 chrome 值在 `buildDefaultChromeTheme`。
8. 跨窗拖拽只保留 `GUIDragRouter`。`GUIApp` 的 `bindDragRouter` / `routeCrossWindowDrag` 是 Router 转发，禁止再加第二入口文件。

Primary 仍是 `GUIWindowHost`，extra 仍是 `GUIWindowManager`；并成一种 session 之前不要假装只有一套。


## 产品循环

唯一 while-loop 是 `AppKernel`。两条产品线在 kernel 之下分叉，不要读成「GameApp vs GuiApp」类型对。

**AppKernel 是共享控制面，不是应用基类——不要为了「让独立 GUI 更轻」而删它。**
它只持有三件每条产品线都需要、且各自实现会失真的东西：单实例 `OsProcessLock`、`AppAutomationRunController`
（exit-after-frame / 墙钟上限 / 远端退出）、以及唯一的事件泵 + 帧计时 + `exit` 判定。
实现 `IAppLoopDelegate` 的成本是 5 个虚函数，而 `GUIWindowHost` / `GUIApp` / `GUIHeadlessHost`
各自只在 `run()` 里写 4 行来构造它。

真正会让人误判的是 `ya-gui-framework` 这个**聚合目标**：它公开拉入 `ya-app-kernel` /
`ya-app-control` / `ya-hierarchy`，于是"GUI framework"看起来等于 GUI + app shell + module system。
要修的是这个聚合边界（见 `.agents/plan/source-layout-subtraction` S2），不是 Kernel 本身。
删 Kernel 会把上面三件事复制到 3 条产品线上，而它们各有 memory
（`control_instance_lifecycle`、`app_teardown_order_and_instance_lock`）记录过坑。

```text
AppKernel
  ├─ GUIApp / GUIWindowHost     GUI-only（无 Scene / ECS / Render3D）
  │    SDL → dispatchEvent → tree.tick → delegate.updateUI
  │    → buildSnapshot → compose → present
  │    GUIWorkbench：IGUIAppDelegate 挂 FWorkbenchSurface
  └─ ya::App                    游戏 / 编辑器产品壳
       GameRuntimeFrameOrchestrator
         tickLogic → EditorModule::onLogic
           scene context | editor camera | prepare compose pipelines
           EditorLayer::onUpdate | pending viewport resize
         tickRender → RenderRuntime world graph
           EditorModule::onViewportCompose
             EditorViewportCompositor
               world RT + recordEditorWorldViewportOverlays
             setViewportDisplayImage
             EditorUICanvasCompositor（仅 Canvas tab attach 时）
               preview tree + grid + recordEditorCanvasSelectionOverlay
               → designer.canvas().image（Canvas tab tick 时包成 Texture）
           EditorModule::onPresentation
             EditorWindowSession::tick（default window）
               → EditorSurface::tick
               rebuild-if-needed → window metrics
               → WidgetTree::tick → shell dialogs
               → pushViewportDisplay → buildSnapshot
               → publishViewportRect → viewport overlay host
             replayUIFrameSnapshot(..., EditorToolSurface)
           submitPresentFrame
         EditorModule::onAfterPresent
           close extras | reclaim empty | orphan GUI sessions
           GUIWindowManager::tickTrees + renderAll
```

Editor 全链路以 `Applications/GameEditor/EditorModule.cpp` 文件头注释为准；不要再造第二条产品宿主。
`EditorWindowSession::tick` 是 Module 侧 chrome 入口；`EditorSurface::tick` 仍是窗口内编排。Tab 由 `EditorTabSpawnerRegistry`
spawn，root 是 `UIElement` / `UICompoundWidget`；attach/detach/tick 只由 `WidgetTree`
驱动。Surface 只编排 shell、dock persist、viewport host bridge 和 dialogs。
禁止 `tab->sync`、禁止 Surface 持有 Tab 控件指针。不要再引入 `EditorPanel` 或中心
事件总线。长线见 `.agents/plan/archive/gui-editor-tab-lifecycle/`。


## 细节参考（按需读，不要全载）

L4 细节按主题切在 `references/`，只在需要展开时读对应的一份：

| 何时读 | 文件 |
| --- | --- |
| 改 WidgetTree（层/输入路由/pointer session/拖放/行为模型/快照/帧生命周期） | `references/widget-tree.md` |
| 改控件、布局契约、SizeToContent、slot 族、UICompoundWidget | `references/layout-and-controls.md` |
| 改动画（tween / 可动画属性 / render transform）、写 DSL 构造 | `references/animation-and-dsl.md` |
| 改 Style / Theme、调色板、画笔、style 失效粒度 | `references/style-theme.md` |
| 改 Dock / 浮窗 / 拖拽 / tear-off 权责 | `references/dock.md` |
| 改 Render2D pass slot、compose surface、Host 窗口与生命周期 | `references/host-and-render.md` |
| 写控件交互行为、做 UX 验收、改自动化场景 | `references/interaction-contract.md` |

GameEditor 是 Application 层，不在本 skill：见 `../game-editor/SKILL.md`。

## 构建 / 测试

```bash
./ya b GUIWorkbench && ./ya r GUIWorkbench              # standalone demo
./ya r GUIWorkbench -- --smoke-actions                  # 端到端自动化
./ya run HelloMaterial                    # 项目流程
./ya run-editor HelloMaterial             # editor
xmake b ya-gui-closure-test && xmake r ya-gui-closure-test
xmake b ya-gui-widgets-test && xmake r ya-gui-widgets-test
xmake b ya-gui-headless-host-test && xmake r ya-gui-headless-host-test
xmake b ya-gui-workbench-workspace-test && xmake r ya-gui-workbench-workspace-test
# windowed frame / process-memory / VRAM summary (same bench_summary.json as the game runtime)
# GUIWorkbench --benchmark Example/GUIWorkbench/Benchmark/GUIWorkbench.bench.json
```

macOS / MoltenVK convergence gate (must be run on macOS, not emulated from a
Windows runner):

```bash
uv run --python 3.12 python Engine/Test/Integration/gui/gui_convergence_macos_validation.py
```



## Parenting vs connection

Two different things. Mixing them produced a failure that was patched four times before the
shape of it was visible:

- **Structure belongs to the element.** `addChild` / `removeChild` are element methods and take
  no tree, because the tree is whatever the element is already in. A parent that is not
  connected builds offline; its subtree is adopted when its root joins the tree, which is the
  path the declarative builders take.
- **Connection belongs to the tree.** `childConnected` / `childDisconnected` own the phases
  (prepare, membership, notify, layout, ticks, caches), and `attachToLayer` is a tree
  operation because it names a system layer.

An element never sequences the tree's phases itself, and no caller needs a `WidgetTree&` to add
or drop a child.

Why this is not a style preference: mounting used to demand that the parent already be in the
tree, so filling a card before attaching it silently lost every child -- four times in one tab,
each time looking like a rendering bug. "Is this widget attached right now" cannot be checked at
compile time; it is dynamic state. Remove the rule instead of catching the violation.

A move is a third operation, not a detach followed by an attach. Inside one tree the
subtree never leaves, so nothing is notified; a behaviour that tears down on onDetached
would otherwise churn on every reorder. Only a cross-tree move leaves one tree and joins
another, and only that one goes through detach plus addChild. The element exposes the move
(`moveChildTo`, `moveChildWithin`, `insertChildAt`) and the tree runs the consequences
(`childMoved`, which bumps the visibility revision only when the parent changed).

## 状态 → 外观：禁止子控件按类型向上查找

控件的**状态**属于拥有状态的复合控件（按钮知道自己是 hover 还是 disabled），控件的**外观**属于绘制它的控件（文本自己拥有颜色）。
两者之间只允许两种通道：

1. **父推值**：状态变化时由父控件把解析好的值写给子控件（`UIText::setTextColor` 由按钮在 hover/pressed/disabled 变化时调用），
   子控件保持哑、不感知父控件类型；
2. **声明式继承**：框架在 `UIElement` 上提供一条向下传递的缝（如 `onInheritedTextColor(std::optional<glm::vec4>)`），
   两侧都只认识 `UIElement`。

**禁止**在绘制路径上 `dynamic_cast` 祖先找具体类型（历史上 `UIText::paintSelf` 就这么找过 `UIButton`）：那是最坏的一种——
依赖方向倒置、每帧一次 RTTI + 向上遍历、而且让「文本画什么颜色」变得不可从文本自身预测。结构守卫：
`grep -n UIButton Controls/Text.*` 必须为空，`Text.h` 不得 include `Button.h`。

## 跨镜像的类型身份

主题/样式的桶键、任何跨 dylib 传递的键，都不能用 `typeid` / `std::type_index` / `typeid(T).hash_code()`：
RTTI 不是每程序一份，arm64 Apple 的 libc++ 会把每镜像的 `type_info` 标成 unique 或 non-unique，
两类副本**必然不相等**，于是 release 下 define 与 find 各自内联到不同镜像就永远找不到。
用 `ya::type_index_v<T>`（编译期类型名哈希）。症状、四条探针数据与复现配方见
[主题桶键的类型身份](../../memories/theme_style_bucket_type_identity.md)。

## 从 style 派生的几何/颜色：入树后必须再解析一次

声明式构建里 `setStyleKey` 发生在控件**入树之前**，而 `resolvedStyle()` 需要树才能套主题补丁——
那一刻它静默返回**默认样式**。于是「family 里写了什么」与「控件实际用的是什么」分叉，且没有任何报错。

同一个坑在同一个 inspector 期里出现了两次，都是靠测量/用例才发现的：

| 症状 | 实际值 | 应为 | 修法 |
| --- | --- | --- | --- |
| 组件头条带 | 24pt（47px @DPR2） | 26pt | `UIExpander::onAttached()` 重调 `applyStyleGeometry()` |
| 按钮标签墨色 | 默认深色 | secondary / hover danger | `UIButton::onAttached()` 重推 `resolvedTextColor()` |

**规则**：任何从 style 派生**几何**（行高、缩进、内宽）或**颜色**（并把它写进子控件/状态）的控件，
必须在 `onAttached()` 里重解析一次；只在 `onStyleKeyChanged()` 里解析是不够的——那条路径同样可能早于入树。
用例（`StyleResolveOnAttachTest`）钉两件事：先设 family 再入树 与 入树后再设 family，**几何/颜色必须相同**；
以及 shipped 的 `expander.header` 仍然是 `24pt / indent 0`（共享的 14 个实例不受新 family 影响）。

**顺带的推论**：判断「这个 family 配置生效了吗」不能看代码，要看像素或 dump。`.inc` 里生成了 token、
family 里赋了值，都可能因为解析时机或绘制分支（如 unframed expander 曾写死 `if (_bFramed && fill.a > 0)`）
而完全不表现。

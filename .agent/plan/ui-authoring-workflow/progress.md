# ui-authoring-workflow progress

**当前进度摘要**：2026-11-04 立项，只做了事实核对与一次内循环测量；未改任何代码。

## 2026-11-04 立项

### 做了什么

- 核对外部讨论（编辑器 UI / 游戏 UI / 设计稿）里的每条建议与仓库现状的差距，逐条落成 `plan.md` 的「起点与已测事实」。
- 测了一次编辑器 UI 的内循环前半段。

### 测量

```
# 2026-11-04，main，release，本机 arm64，其余构建槽位空闲
touch Engine/Source/Applications/GameEditor/UI/Shell/EditorSurface.cpp
UV_CACHE_DIR=/tmp/uv-cache uv run --python 3.12 python Script/agent/ya_build.py ya-game-editor
```

| 项 | 数值 |
| --- | --- |
| xmake 自报构建 | 10.971 s |
| 墙钟（含包装器/排队） | 14.55 s |
| 实际重编单元 | `unity_8.cpp` 整块（unity build） |
| 机器 | 8 jobs（4.4 GiB free / 15.4 GiB） |

**没测**：`./ya run-editor` 到首帧的时间。合计才是「改一行 → 看见」，UAW-0 要补上。

### 结论

- 编辑器 UI 内循环落在 10–60 s 档的下沿：不该引入任何中间格式，该做热重载（UAW-4），但先补 UAW-0 的数。
- 游戏 UI 的内循环已是热的（`EditorGameUIPreview` 按文档 revision 重建，0 编译），瓶颈不在速度，在"只有开编辑器才看得见"。

### 剩余

- UAW-1 / UAW-2 / UAW-3 未开工。

## 2026-11-04 方向定稿（同日第二轮）

四个待拍板问题全部答完，写进 `plan.md` 的「已定」：信封层 id、UUIDv7、native program + `./ya ui render` 转发、
本线独立会话推进。

新增一条硬需求并改写 UAW-2：**不开编辑器就能看到内容，并且能一眼指出是哪个节点**。据此把主产物从 PNG
改成 HTML 投影（`data-node-id` + 内置悬浮脚本 + F12），PNG 降级为"只给人看"。

代码核对结论（决定实现路径）：

- `UIFrameSnapshot` 是绘制包，`UIFrameDrawItem` 只有 rect / 颜色 / 文本 / 纹理，**没有节点身份**
  → 投影必须走 `UIElement` 树，不能走 draw item（否则得到匿名 div，F12 指不出是谁）。
- `fields.__base__` 由 `ReflectionSerializer` 生成、按父类名分组；几何被 `UIDocument::fromJson` 明文拒绝
  → "身份属于信封"与既有代码一致。

## 2026-11-04 UAW-2 v0 落地（分支 agent/uaw2，车道 worktree ya-wt-gui）

样品先跑通，再谈扩展。

- 新增 `Engine/Programs/UIRender`（target `ya-ui-render`）：读 `.yaui` → `UIDocument::fromJson` → `instantiate()` →
  `WidgetTree` 挂到 Content 层 → `tree.layout()` → `dumpWidgetTree` 写 `layout.json`。不绘制、不启窗口、不碰 GPU。
- 新增 `Script/ya_ui_to_html.py`：把 manifest 投影成自包含 `ui.html`（绝对定位、`data-path/name/type/rect`、
  悬浮高亮、点击复制 path）。**布局零计算**：left/top 全部是引擎数值减父原点，禁止 flex/grid。
- 实测：`Engine/Programs/UIRender/Sample/hud.yaui`（1280×720，HUD = TopBar / Minimap / UnitCard / ActionBar / TurnBanner）
  跑出 rect 与手写 anchor 完全一致（TopBar 0,0,1280,56；Minimap 24,524,240,160；UnitCard 896,564,360,132；
  ActionBar 320,628,640,72；TurnBanner 380,24,520,40）。
- 踩到并修掉的两处（都是"看起来像设计如此"的类型）：① 层根节点 0..1 覆盖整屏且不透明，会把前面所有层盖掉
  → 层根必须 transparent + pointer-events:none；② 子节点若用绝对坐标嵌在父节点里会被二次偏移 → 发相对偏移，
  `data-rect` 保留绝对坐标作为判据。
- 未做：样式（底色/圆角/边框仍取 type 的近似色）、SVG、`--check`、`./ya ui render` 包装。

## 2026-11-05 离屏出图：录制解耦完成，无窗口设备打通一半

目标从"设计稿能看"推进到"引擎自己出图"（T3），因为浏览器近似永远不可能和引擎一致（字体、九宫格、图集）。

- 录制解耦（`09dbf6fa8`）：`recordGuiSnapshotInto` 的录制主体抽成 `recordGuiSnapshotToSurface`，
  present 不再是入参。窗口路径保留 acquire/swapchain 校验/扩展回调后转调。
- 归位（`ed6addcb4`）：函数移到 `GUI/Compose/GUISnapshotRecord.h`。放 host 里会让"截图"依赖 SDL 与窗口生命周期。
- 无窗口设备（本笔）：Vulkan 后端原本**明确拒绝** `startupSurfaces` 为空（`initInternal` 直接 return false），
  而 `VulkanRender.h` 的 `hasStartupSurfaces()` 注释却说"空 = 纯离屏设备"——头文件与实现自相矛盾。
  三处假设被移除：空集合拒绝、`presentQueueFamilies[0]` 越界、instance/device 把 `VK_KHR_surface` /
  `VK_KHR_swapchain` 标为必需。现在空集合=离屏形状，图形队列族兼任 present 族，呈现扩展降为可选。

**验证边界**（说清楚，不给结论加戏）：窗口路径逐字节未变——`GUIAppHost offscreen parity diff pass=true
differing=0 ratio=0.0000`（frame 3，--start-page Editor）。**未验证**：整帧离屏录制 + 读回，
首个消费者仍在 `VulkanCommandSink::applyUnsupported` 中止，是下一步要查的东西，不在本笔声称范围内。

**下一步**：① 查 `applyUnsupported` 的 cmd 是哪一条（大概率是 2D compose 需要的某个状态在离屏 target 上
没被声明）；② 通了以后加像素断言（面板底色/名牌金/正文黑，±2/255）；③ 再谈 `./ya ui shot` 包装。

## 2026-11-05 无窗口出图跑通（离线 GPU，无 swapchain / 无 present）

`ya-ui-render --gpu-shot <out.bmp>`：读 `.yaui` → instantiate → layout → buildSnapshot →
自建 `GUIRenderSurface`（`createOffscreen`）→ `recordGuiSnapshotToSurface` → 提交 → 读回 → BMP。
**exit=0，无窗口、无 swapchain、无 present。**

一路上都是"对 surface 的无条件假设"，按顺序被打掉：

1. `initInternal` 拒绝空 `startupSurfaces`（前一笔已修）；
2. 队列计划 `presentQueueFamilies[0]` 越界（前一笔已修）；
3. instance/device 把 `VK_KHR_surface`/`VK_KHR_swapchain` 标为必需（前一笔已修）；
4. **CLI 没有设 `VK_ICD_FILENAMES`** → loader 找不到 MoltenVK → `VK_ERROR_INCOMPATIBLE_DRIVER`。
   GUI 宿主由 `AppBootstrap` 做，命令行工具必须自己做；
5. **没有 `setShaderStorage`** → 管线创建时 `_render->getShaderStorage()` 是空指针。宿主的
   `ShaderStorage(ShaderProcessorFactory().withShaderStoragePath(...).withCachedStoragePath(...))`
   这一段是每个入口都要写的；
6. **销毁顺序**：先 `render->destroy()` 再释放 readback buffer，会以 VMA 泄漏开头、以崩溃收尾。

**复用**：新增 `Render2D/ScreenDrawSession`，把"纹理库 → 按目标格式准备管线 → 绑定 recorder"这三步
收进一处。此前 `GUIAppHost`、`GUITrayPresenter`、两个 device test 和这个工具各写了一遍。

**已知缺口**：出图里**没有文字**——工具只注册了合成字体（供 layout 量尺寸），没有像宿主那样
`FontManager::loadUiFontStack` 建 GPU 图集，所以 `text` 绘制项没有可采样的字形纹理。
下一步：接字体栈 + `flushPendingGlyphs`，然后加像素断言（面板底色 / 名牌金 / 正文黑）。

### 2026-11-05 补：离屏出图有文字了

- 字体必须在**布局之前**加载：文本在 layout 时解析 `Font`，设备/图集晚到就没人引用它。因此
  `prepareGpuShotDevice()` 提前到 `instantiate()` 之前，加载与宿主相同的
  `FontManager::get()->loadUiFontStack(render, "inter", 18)`；只有非 `--gpu-shot` 路径才继续用合成字体。
- 结果：正文、选项序号与文字、提示行都出现在离屏图里（此前只有底色和色块）。
- 关闭时补 `FontManager::get()->clearCache()`（图集是进程级资源，设备先销毁会让
  `vkDestroyImageView` 打到已销毁的设备）。
- **仍开放**：① 发言人 "Warden" 在 GPU 图里缺失，但 CPU 侧 `--dump-paint` 的绘制项里明确有它
  （金色、y=416），说明不是布局问题，"画了但没画出来"；② 关闭仍是 exit 134，仍剩 1 条 VMA 泄漏。

### 2026-11-05 收尾：两个开着的问题都关了

1. **发言人没画出来**：不是绘制问题。适配层把 Header / Speaker / Hint 的行高**钉死**成 28/16（那是按合成字体
   量出来的），换成真实字体后字形更高，整行被面板内容区裁掉——只在上沿露出一条笔画。改成不钉行高、由内容决定，
   "Warden" 正常出现。教训：**设计稿里的"这一行多高"如果写成固定值，它就是按字体度量猜的**；行高应交给内容。
2. **exit 134 + VMA 泄漏**：真因是对象生命周期，不是销毁顺序本身——widget 树持有 `shared_ptr<Font>`，
   设备销毁时字体图集还活着，`vkDestroyImageView` 打到已销毁的设备。修法是把树**限定在作用域里**，
   先析构树，再 `clearCache()`，最后才 `render->destroy()`。现在 `exit=0`，无 VMA 泄漏、无 invalid device。

```
ya-ui-render: /tmp/gpu-shot/final.bmp (1280x720, offscreen GPU, no window)
exit=0
```

### 2026-11-05 最小闭环跑通（设计 → 出图 → 实现 → 返图对比）

链路与命令：

```bash
# 1. 设计：TSX 页面 + 每个状态 1:1 页
cd Script/ui-design && bun run build.tsx        # pages/dialogue.html, pages/dialogue.<state>.html
# 2. 实现：组件树 -> .yaui
uv run --python 3.12 python adapters/ya-yaui/emit.py
# 3. 引擎出图（无窗口）
ya-ui-render <doc> --size 1280x720 -o out --gpu-shot out/engine.bmp   # exit=0
# 4. 返图对比：并排 + 四点取色
uv run --python 3.12 python Script/ya_ui_compare.py design.png engine.bmp side-by-side.png
```

第一次对比的结果（`Dialogue / choices`）：

| 事实 | 设计 | 引擎 | 差 |
| --- | --- | --- | --- |
| 面板 | (251,246,236) | (241,237,227) | 10 |
| 发言人 | 同上（取样点落在底色上） | 同上 | 10 |
| 选项行 | (81,73,58) 文字色 | **(204,204,204) 默认灰** | **146** |

两条判读：

1. 面板的 10 不是缺陷：`.yaui` 里面板是 **96% 不透明**，叠在深色清屏色上必然比 CSS 的实色暗一点。
   要一致，要么设计稿也按 alpha 画，要么实现改成不透明——这是**决策**，不是 bug。
2. 选项行的 146 是真缺口：`engine.button` 只有 `_bLabelInkFromState` 一个可反射外观字段，没有填充色，
   外观完全来自主题；而离屏树**没有主题**，于是落回后端默认灰。设计稿里的"羊皮纸底 + 金色描边选中态"
   目前无法用适配层表达。下一步要么给按钮加填充覆盖字段，要么把行改成 border + 内容 + 命中区。

**闭环判定**：设计稿（TSX）→ 组件树 → 适配层 → `.yaui` → 引擎离屏出图 → 并排对比并出数字，
一次跑通、可重复（rebase 后重跑结果一致）。**剩下的迭代内容是上面第 2 条**，它需要先拍板实现方式。

### 2026-11-05 布局差这么多的原因：适配层翻译错了，不是引擎做不到

第一次并排对比里两侧根本不是同一个结构。逐条对上之后（`adapters/ya-yaui/emit.py`）：

| 症状 | 真因 |
| --- | --- |
| 面板宽度 960 vs 设计的 1152 | 画布 slot **写死** `960x400`，而设计是左右各 64 边距 |
| 高度 300 且提示溢出到面板外（y=702） | 同上，高度也写死；内容超了没人管 |
| 选项行横跨整块面板、压到头像列上 | 适配层把 Choices 放在 Column 的**同级**，而设计里它在文本列内 |
| 头像被拉成 104×260 | `sizeRule=Fill(1)` 被当成"固定尺寸"，纵向 `crossAlignment=Stretch(0)` 于是撑满 |
| 选项的序号单独占一行 | `ChoiceContent` 用了 `_direction=1`（竖列），设计是一行 |

改法：结构**一比一照抄组件**（Panel = 行[强调条, 头像, 文本列]，文本列里竖直排 Speaker/Body/Choices/Hint）；
slot 用对枚举（`Auto=0 / Fill=1`、`Stretch=0 / Start=1`）；面板高度交给内容；`ChoiceContent` 改回行。

结果（同一份 `Dialogue/choices`）：面板 x=64 w=1152，头像 104×104，文本列 x=215 宽 981，
选项在文本列内，提示回到面板内。并排图上两侧已经是同一个版面。

**仍未闭合（都是设计里"外观"而非"版面"的部分）**：选项行的底色/选中描边仍是后端默认灰、
头像没有贴图、提示行左对齐而设计是右对齐。第一条需要 `engine.button` 有填充覆盖字段（或换行结构），
后两条是适配层可以补的。

### 2026-11-05 布局对齐：逐节点量到 0 差（除两处已知）

做法：把设计页用 headless Chrome 注入探针取 `getBoundingClientRect`（临时文件在 /tmp，不入库），
和引擎 `layout.json` 的 rect 都换算成**相对面板原点**再逐节点比。

| 节点 | 引擎（相对面板） | 设计 | 差 |
| --- | --- | --- | --- |
| Portrait | (20, 20, 104×104) | (20, 20, 104×104) | 0 |
| Speaker | (136, 20, 100.5×39) | (136, 20, 97×39) | 3.5（宽度） |
| Body | (136, 69, 996×30) | (136, 69, 996×30) | 0 |
| Choices | (136, 115, 996×130) | (136, 115, 996×130) | 0 |
| ChoiceRow1 / Row3 | y=115 / 207，高 38 | y=115 / 207，高 38 | 0 |
| 面板 | w=1152 h=292.1 | w=1152 h=265 | **+27.1** |

为了让这些数字对上，改动都是"把设计的规则搬进适配层"，不是调参凑数：

- `.panel` 的水平 padding 挪到子节点上，强调条才能贴在面板左边缘而**不占流宽**（3 + 5 + gap 12 = 20）；
- 文本类节点用 `Fill + crossAlignment=Stretch` 才会横跨整列（默认 `Start` 是按内容收缩的）；
- 行高/间距全部来自 `page.css`：row 38、choices gap 8、margin-top 6、run gap 14、body line-height 1.65→30；
- speaker 是"带内边距的 pill"，而 `UIText` 没有 padding 字段 → 用 container(padding 4/14) + border 包一层；
- hint 用 `Fill + _hAlign=2` 右对齐（`_hAlign` 要写在 `fields` 下，不是 `fields.__base__.UIElement`）。

**两处未闭合**：

1. 面板高 **+27.1**：设计的 hint 是 `position:absolute; right:20; bottom:10`，不占流；放进流里就会
   多出"提示行高 17 + 列间距 10"。试过把 hint 做成面板的 canvas 子节点，实测被算到屏幕外（x≈2090），
   说明当前 canvas slot 的 anchor/pivot 组合在这个父级上不成立。要么引擎补真正的 overlay 语义，
   要么接受这 27px。
2. 选项行宽度 100.5 vs 97（speaker pill 的边框 + 字体度量差 3.5px）。

### 2026-11-05 一个 DSL，两个渲染器（语义等价）

确认的模型：**设计稿不是 HTML 稿**。组件只描述"这块界面是什么"，产出一棵语义 IR；
两个渲染器各自把 IR 变成像素，且**只允许使用两边都能表达的语义**。

```
system/screens/dialogue.ts
   └─ components.tsx  ──►  pages/dialogue.ir.json   ← 唯一事实
                             ├─ render-html.ts      → HTML/CSS（预览、评审）
                             └─ adapters/ya-yaui    → .yaui（引擎，离屏出图）
```

词汇表（两边一一对应，加规则必须同时加两处）：

| IR | HTML | 引擎 |
| --- | --- | --- |
| box.direction | flex-direction | _boxLayout._direction |
| box.spacing | gap | _boxLayout._spacing |
| box.padding | padding | _boxLayout._padding |
| box.size=fill | flex 填充 | UIBoxSlot sizeRule Fill |
| box.cross=stretch | align-self stretch | crossAlignment 0 |
| box.background | background + border | engine.border 包一层 |
| text.lineHeight | line-height | 文本 slot 高度 |
| frame.anchor=bottom-center | absolute + bottom | UICanvasSlot pivot (0.5,1) |

**为了等价而改设计的一处**：hint 原本是 `position:absolute`，引擎没有 overlay 槽位，
两边不可能等价 → 改成流内 footer（设计语义让步于共同词汇）。这不是"实现追不上设计"，
而是词汇表太小：要么扩充词汇（overlay），要么设计不使用它。**先选后者**，因为 overlay
语义目前两边都没有。

**同一个 IR 的等价验证**（`Script/ya_ir_parity.py`，两边 rect 都换算到面板原点）：

| 节点 | HTML(rel) | 引擎(rel) | 最大差 |
| --- | --- | --- | --- |
| Panel | 1152×290 | 1152×285.5 | 4.5 |
| Portrait | (21,21,104,104) | (20,20,104,104) | 1.0 |
| Text | (137,21,994,248) | (136,20,996,245.5) | 2.5 |
| Body | (137,70,994,30) | (136,67,996,29.7) | 3.0 |
| Choices / 行 | (137,110,994,130) | (136,106.7,996,130) | 3.3 |
| Hint | (137,250,994,19) | (136,246.7,996,18.8) | 3.3 |

残余 1px 来自 CSS 的 border-box vs 引擎把边框画在外侧；约 3px 是 line-height 的取整累积。
**同时解决**：选项行不再是 `engine.button` 的默认灰——IR 里它就是带背景的 box，
适配层发 `engine.border` + 容器，选中行两侧都是羊皮纸底（取色差 0）。

**作废**：`runtime.tsx`（自造 vdom）与 `page.css`（手写布局 CSS）已删除——它们是"第二份事实"。

### 2026-11-05 三件事：边框语义、overlay、三屏

**① 边框语义统一**：IR 里 `box.stroke` 声明之后，**尺寸一律按外框**（CSS `border-box` 的口径）。
引擎把描边画在被包节点**外侧**，所以适配层给 slot 的宽高减 `2*stroke`，外框就与 CSS 相等：
图片 106→104、选中行 38 与 CSS 一致。残余只剩"引擎上报的是内容框、CSS 上报的是边框框"这一条
**度量口径**差异（1px × 每层），不是几何错位。

**② overlay 补上了**：引擎本来就有 `UIOverlaySlot`（`EUIOverlayAlignment: Fill=0/Start=1/Center=2/End=3`，
JSON `{"type":"overlay",hAlign,vAlign,padding,preferredSize}`），还有 `engine.overlay` 容器。
之前用 canvas slot 当 overlay 是选错槽位——canvas 是给 `engine.panel` 那种锚定布局用的。
现在适配层遇到带 `overlay` 标记的子节点就生成 `engine.overlay` 栈：流式子节点 Fill，浮层子节点按
End/End + padding 定位。**hint 回到绝对定位**，面板高度因此从 292 回到 254.7（HTML 侧 261）。

**③ 三屏并跑**：`Script/ya_ir_parity.py` 现在自己驱动 headless Chrome 取 rect（探针写在 /tmp 的副本里，
仓库里的页面仍是纯文档），一条命令对比一屏：

| 屏 | 面板(html/引擎) | 位置最大差 | 备注 |
| --- | --- | --- | --- |
| default | 1152×146 / 1152×144 | 3.0 | 无选项行（两侧都缺，符合预期） |
| choices | 1152×261 / 1152×254.7 | 3.3 | 行高/间距一致 |
| narration | 1152×146 / 1152×144 | 3.0 | speaker 文案长，宽度差 13.7 是字宽 |

剩下的差异只有两类，都不是布局错位：
1. **字形推进**：浏览器与引擎字体度量不同（hint 宽度差 33.7，但**右边缘对齐在 1px 内**，因为右对齐）；
2. **度量口径**：引擎上报内容框，CSS 上报边框框，差 `2*stroke`。

要压到 0，下一步得给引擎的布局矩形一个"含描边"的口径（或在比对脚本里统一换算），
这是**报告口径**问题，不是摆放问题。

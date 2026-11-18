# 2DRpgPrototype 设计稿层

这一层解决的是**视觉方向**，不是实现。产物不进运行时，也不成为第二份布局数据：真源仍然是
`Content/UI/*.yaui.json`（结构）与引擎（布局），这里只决定"应该长什么样"。

## 为什么需要它

2026-11-04 的结论：这个项目的 UI 同时混了三种视觉语言——

| 来源 | 表现 | 证据 |
| --- | --- | --- |
| Kenney UI Pack | 亮灰/亮蓝按钮，圆角 + 底部投影条 | `Content/Textures/UI/button_rectangle_depth_flat.png` 主色 `(218,220,231)` |
| 自写面板 | 暗蓝灰面板 `[0.08,0.1,0.12]`、圆角 10 | `Content/UI/Dialogue.yaui.json` 的 `engine.border._color` |
| 像素场景 | 俯视瓦片、低饱和土色 | `Content/Textures/tiny_*.png`、`Tilesets/*.yatileset.json` |

三者各自成立，叠在一起就是"每块单独看还行、整体不像一个游戏"。这不是布局问题，所以投影器
（`ya ui render` / `--dump-tree`）解决不了——它回答"哪块在哪"，不回答"该长什么样"。

## 两份产物：画布与单图

| 产物 | 用途 | 为什么是这个形态 |
| --- | --- | --- |
| `board/index.html`（`gen_board.py`） | **设计板**：一屏看到总览 / 状态矩阵 / 单屏详图，滚轮缩放、拖拽平移 | 画布本质是一个应用，不是一张图。SVG 单文件只有一个坐标系，多帧 + 缩放 + 平移做不了 |
| `mock/*.svg`（`gen_dialogue_mock.py`） | 单屏定稿图，可直接拿去对比或当资产参考 | 矢量、可 diff、无依赖 |

两者共用 `tokens.json`。画布里浏览器负责排版（这是设计稿，不是实现真源）；单图里坐标是写死的。

## 约定

- `tokens.json`：唯一手写输入。配色方案（`daylight` / `dusk`）、字阶、圆角/描边、版式间距。
- `gen_board.py`：生成设计板；屏幕清单与状态是**数据**，加一屏 ≈ 写一段语义标记，不是重画坐标。
- `gen_dialogue_mock.py`：生成单屏三态 SVG。
- `mock/`、`board/`：产物。**只读，不要手改**。
- `regen.py --check`：重生成后与磁盘逐字比较，不一致即非零退出（和仓库根 `Design/regen.py` 同一套纪律）。

改视觉先改 `tokens.json`，再跑 `regen.py`；直接改 `mock/*.svg` 会让 token 与产物分叉。

## 尺寸与状态

- 基准分辨率 1280×720（与 `Content/Scenes/*.scene.json` 一致）。
- 三态是**同一块**在空/有选项/旁白之间的切换，所以块高必须由内容驱动、不能各写死一套。

## 这一版的选择（可直接推翻）

- **日光羊皮纸（默认）**：面板 `#fbf6ec`、描边 `#c3b193`、强调 `#9a6b2f`。第一版做过暗色（`dusk`），
  用户反馈"太暗"，因此改成默认 daylight；`dusk` 仍然保留，切换 `defaultScheme` 即可整板换色。
- **衬线字**：叙事类文本用 serif（Georgia / 思源宋体一类），与像素场景形成"画 vs 字"的分层。
- **一条强调条**：对话框左侧 3px 金条取代"整块边框高亮"，避免颜色越加越多。

## 从稿到实现（对照表）

| 稿 | 实现位置 |
| --- | --- |
| 面板 fill / 边框 / 圆角 | `engine.border._color` / `_cornerRadius` |
| 发言人名牌 | 子节点 `engine.border` + `engine.text`（金色 `#c8a35a`） |
| 正文颜色与字号 | `engine.text._color` / `_fontSize` |
| 选项行高与选中态 | `engine.container` + 选中行改底色/描边 |
| 底部提示 | `engine.text`，`muted` 色 |

## 已知未做

- 九宫格贴图还没换（当前是 Kenney 亮色包），所以**按钮**的稿子等资产决定后再出。
- 场景构图板、战斗 HUD、资产风格准入检查（主色分布 / 明度直方图 / 边缘密度）都还没有。
- 字体：稿里用 Georgia 占位，落地要确认工程里可用的中文衬线字。

## 产物与版本控制

- **入库**：`tokens.json`、两个生成器、`regen.py`、`mock/*.svg`、`board/index.html`。
  它们都是文本，能 diff、能 review、能 `--check`。
- **不入库**：所有 `*.png` 与仅用于栅格化的 `*.html` 包装（见 `.gitignore`）。
  生成物随时可从源重建，进历史只会让二进制变胖且不可评审。
- **例外**：gold image（视觉回归基线）可以入库，但那是**被门禁读取**的基线，应放在
  读取它的门禁旁边，而不是这个目录。
- 本地看图：
  ```bash
  # SVG 直接浏览器打开即可；PNG 只是给不会开浏览器的人/贴评论用
  "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome" --headless=new \
    --screenshot=mock/dialogue-choices.png --window-size=1280,720 mock/dialogue-choices.html
  ```

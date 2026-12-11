# UI 工作流：词汇层、渲染层、事实层

2026-11-04 方向讨论。回答了三个问题：要不要一个能生成 html/tsx/svg/yaui 的 DSL；C++ DSL 处在什么位置；
这套东西如何不只在某一个 example 里成立。

## 结论

**不做"一个 DSL 渲染一切"，做"一套词汇、多个消费者、每层一个真源"。**

理由不是保守，是布局模型不同：`.yaui` 是 slot（box/canvas/overlay），编辑器 chrome 是 C++ builder 的
slot，HTML 是 flex/grid，SVG 是绝对坐标。一份 DSL 同时生成四种，只能产出最低公分母；数值互相不可迁移
（这一点已经验证过：gallery 的 flex 数值搬到 slot 上等于重写）。

## 三层

| 层 | 内容 | 谁写 | 真源地位 |
| --- | --- | --- | --- |
| 词汇层 | 组件名 + 参数 + 视觉 token | 人和 AI | **唯一手写输入** |
| 渲染层 | board(HTML) / SVG / `.yaui` / C++ builder | 生成器 | 产物，不手改 |
| 事实层 | 引擎布局（WidgetTree / `.yaui` 实例） | 引擎 | **几何的唯一权威** |

词汇层与事实层之间没有第三份真相：渲染层的每种产物都是"同一份词汇的另一种写法"，几何只在事实层产生。

## 循环

```
① 冻结词汇与 token      components.json + tokens.json
② 板子出意图            gen_board.py → 一屏看全部界面 / 状态矩阵 / 详图
③ 实现                  游戏 UI：yaui 生成器  |  编辑器 UI：C++ builder（同名组件）
④ 事实对照              --dump-tree / ya ui render → 投影图，与板子并排
        ↑                              │
        └──────── 差异就是下一轮的输入 ┘
```

第 ④ 步是关键：**稿子是意图，投影是事实，两者并排才有判据**。只看稿会自我说服，只看真机不知道目标。

## C++ DSL 的位置

**它是实现后端，不是设计源。** 具体两句话：

1. 游戏 UI：`.yaui` 是数据，C++ 只负责 instantiate —— C++ 不在设计链路里。
2. 编辑器 chrome：没有数据文件，C++ builder 就是结构本身。因此它的"设计稿"只能来自
   **树 dump（事实）→ 重画（意图）→ 改 builder（实现）**，不能反过来从设计稿生成 C++。

**不生成 C++ 代码**是刻意的：生成的 builder 代码会立刻变成没人敢改的第二真相。折中做法是让 C++ 侧有一个
**具名组件注册表**（`GT_ToolbarGroup`、`GT_PropertyRow`…），与 `components.json` 同名；生成的只有
`.yaui`、HTML、SVG 这些**数据**，不含代码。

## 落点（避免根目录膨胀）

| 内容 | 位置 | 理由 |
| --- | --- | --- |
| 组件词汇 `components.json` | `Engine/Source/Framework/GUI/Tooling/` | 与 C++ 的具名 builder 同处，名字才有唯一归属 |
| 跨项目生成器 | `Script/ui/` | 跨 example 共享，属于 agent 工具链 |
| 项目 token / 板子 / 单图 | `Example/<Project>/Design/` | 项目命名空间，已验证（2DRpgPrototype/Design） |

## 现状与差距

- 已有：`Example/2DRpgPrototype/Design/`（tokens + 板子 + SVG + `--check`）、`ya ui render` 与
  `--dump-tree` 投影、`dumpWidgetTree` 事实导出。
- 缺：组件词汇表；`.yaui` 生成器的组件层（`text()/box_slot()` 在三个脚本里各有副本且已分叉，
  见 `progress.md` 2026-11-04 记录）；板子里 Battle HUD / Inventory / Title 仍是占位。

## 待拍板

1. **组件词汇第一版覆盖到哪**：只覆盖游戏 UI（快，能立刻接上板子与 yaui 生成器），还是同时给编辑器 chrome
   建具名 builder 注册表（贵，但编辑器 UI 才会进入同一套语言）。
2. **`components.json` 的权威位置**：放 `GUI/Tooling`（跟 C++ 同处，但跨 example 都要读引擎目录），
   还是放 `Script/ui/`（工具侧，但 C++ 反而不方便引用）。
3. **第三个消费者什么时候接**：`to_svg`（给美术/导出）已经在做；`to_tsx`（交互原型）只在真的需要
   状态切换时才接，避免多一条没人维护的渲染路径。

## 不做什么

- 不做能渲染一切的统一 DSL（布局模型不同，必然最低公分母）。
- 不从设计稿 codegen C++（第二真相，且 review 成本高于手写）。
- 不让板子里出现生成器做不到的组件（设计稿承诺不了实现，就是下一次返工的源头）。

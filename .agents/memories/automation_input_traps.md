---
title: 自动化输入注入的两个陷阱
triggers: 自动化输入注入的两个陷阱——wheel 的 delta 不是像素（每单位 4px，别按事件次数判断）、DragFloat/Combo 行会吃掉 wheel（滚不动≠到顶）；报布局 bug 前先取 content/viewport/maxScroll 三个数
domain: gui
---

# 自动化输入注入的两个陷阱（2026-10-26）

结论来自一次**误报 bug**：报告说"Render 面板滚不到 Anti-aliasing，dock 测量错了"，打点后发现
`maxScrollOffset = contentHeight - viewportHeight` 在四个面板上都成立（Render 1797.58 / Hierarchy 1768.02 /
Inspector 0 / Content 0）。面板没错，是注入脚本读错了信号。

## 陷阱 1：wheel 的 delta 不是像素

`input.inject_wheel {deltaY}` 走的是`delta × 滚动步长`，实测**每单位 4 逻辑像素**。所以
"40 次 × 12px = 480px"实际只滚了 40 × 12 × 4，或者更常见的是把"循环跑完了"当成"到达 clamp"。

**做法**：每次事件后重新 `editor.ui.find` 拿 rect，按 `rect.y` 判断是否进入可见带，而不是按事件次数。

## 陷阱 2：行内控件会吃掉 wheel

指针停在 DragFloat / Combo / 滑块行上时，那一行**按设计消费滚轮**（滚轮调值）。此后怎么滚该行都不动，
很容易被读成"已经到顶"。

**做法**：把指针移到面板空白区（或行外）再滚；或者滚之前先 `editor.ui.find` 确认指针下不是交互控件。

## 判据：先证明"够得着"，再报 bug

1. `editor.ui.find` 的 `visible` 是"自身可见且未被祖先剪裁"，先信它；
2. 报布局问题前先取三个数：`contentHeight`、`viewportHeight`、`maxScrollOffset`，确认公式与 clamp 位置；
3. "最后一行够得着"的判据是 **max 处 content 下边缘落在 viewport 下边缘上**（见 `ScrollRangeTest`），
   不是"存在一个非零 max"。

这类误报的代价不小：它在计划里写成了一条不存在的 bug，还差点让下一个人去重构 dock。

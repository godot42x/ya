# R3：wrap 布局 + 文本 overflow 恢复 review（fuzz/对抗）

- 日期：2026-11-19
- 批次：R3（wrap 布局、按宽度测量、文本 overflow、expander 几何）
- 结论：**按当前 main 结构重写后合入**。不改基础架构，不 cherry-pick 旧文件。

## 范围与来源

既有实现里这条能力实际由 6 个连续提交组成（此处不记 hash，hash 只在本地台账）：
wrap 布局 → 按给定宽度测量 → 宽度约束沿容器链下传 → 记住 arrange 宽度 → box 按 arrange 宽度定子项 → 文本 overflow/expander。
前 5 个是同一能力的连续修正，拆开单独移植会产生“能编译但功能半截”的中间态；本批按当前 main 的结构合并为
**layout+wrap 一笔、text+expander 一笔**，另加一笔文档记录。

## 与当前 main 的差异 / 重写点

1. **布局头文件已拆分**：既有实现是单个 `UILayout.h/cpp`，当前 main 是 `UIBoxLayout.h` / `UIContentLayout.h` / `UIWrapLayout.h` 等
   typed headers。wrap 实现放进当前 `UILayout.cpp`（与现有各 layout 同文件），声明放 `0_include/GUI/Layout/UIWrapLayout.h`。
2. **宽度约束是 opt-in**：`UILayout::measureForWidth` / `UIElement::computeDesiredSizeForWidth` 默认委托给 plain measure，
   只有 wrap 面板和容器/内容宿主覆盖。这样不会绕过 `UISizeBox` 等自己覆盖 `computeDesiredSize` 的控件。
3. **宽度只沿可确定的链下传**：垂直 box / 单子内容宿主下传；水平 box 不下传（子项按权重共行，没有唯一宽度）。
   scroll 按自己将给内容的 cross 宽度提问；`WidgetTree::layout` 最多 4 趟收敛，避免“本趟产生的 dirty 被本趟清掉”。
4. **测试 API 适配**：既有实现的 `tree.attach` / `addChild` 在当前 main 已改为 `attachToLayer` / `addDetachedChild`；
   `TestGui.h` 在 main 不存在，测试内用局部 `findText`（与 `TextRasterTest` 一致）。
5. **UIGeometry 不纳入本批**：它来自 既有实现的 unity-build helper 收纳提交，不是本 feature 的消费者；当前 main
   仍有 3 处本地 `pointInRect`，去重应单独做（否则本批只增一个无调用者的头文件）。台账中记为“待另批”。
6. **UI 文档格式变化**：`UIText` / `UITextField` 新增反射字段 `_overflow`（默认 `Clip`），resave 基线 4 个 hash
   按新格式刷新；示例 `.yaui` 文件不重存（与 既有实现同一做法，只刷新 baseline）。

## fuzz / 边界检查

wrap：
- 子项宽于行：单独占一行且不参与居中对齐（已有测试）；spacing/lineSpacing 不 clamp 负值，后续可加防御。
- `columns=0`（流式）与 `columns` 大于子项数；`measureForWidth(0)` 回退到 plain measure；空 children 返回 padding。
- `measure()` 在首次 arrange 前只回答单行（诚实），arrange 后回退到 `_lastArrangedWidth`；宽度改变时 `invalidateMeasure`。
- 4 趟上限防止不收敛的布局锁帧；`hasLayoutDirtyInSubtree` 每趟 O(n)，当前树规模可接受。

文本 overflow：
- 空串、字体缺失、`maxWidth <= 0` 时原样返回；ellipsis 自身宽于 `maxWidth` 时返回单个 `…`；UTF-8 按码点截断。
- 只改**绘制字符串**，`getText()`、measure、commit payload、caret offset 不变；`_bWrap` 开启时忽略 overflow（换行优先）。
- TextField 仅在**未聚焦**时截断，聚焦时保持真实 glyph 与 caret 对齐；建议后续加真实字体光栅的视觉用例（当前用探针字体）。

expander：
- `headerHeight <= 0` 用 framed/unframed 默认；`indent < 0` 用默认；`setFramed` / `setStyleKey` 顺序无关；
  主题缺失时回退到默认。`setStyleKey` 新增 `onStyleKeyChanged` 钩子，只在 key 真正变化时触发。

## 验证

- `./ya b ya-testing` 通过。
- 全量 `ya-testing --gtest_filter='-GUIWindowManagerTest.*'`：1973 PASSED（排除已知 Vulkan surface 环境失败）。
- 新增 WrapLayoutTest 7 例、TextOverflowTest 7 例全部通过。
- `./ya run-editor HelloMaterial -- --exit-after-frame=1 --log-level=warn`：exit 0，无 VMA Leak。
- `./ya lint --only docs-index` 通过。

## 后续

- `pointInRect` 去重（UIGeometry）单独一批；`WrapPanel` 若要进 declarative builder 再补注册。
- Editor Debug 面板（R4）是 wrap 布局的第一个真实消费者；迁移时用 9 行网格做视觉验收。

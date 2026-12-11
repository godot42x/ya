# B2 theme/tooling 对账（main 手写 EditorTheme vs uaw2 EditorThemeTokens.inc）

结论：**本批不搬生成链**。main 的 `EditorTheme.h` 与 uaw2 的 token 在多个可见值上不同，
直接替换会静默改变现有编辑器画面；token 生成链应随具体屏幕重做时逐项接入。

| 常量 | main | uaw2 token | 差异 |
| --- | --- | --- | --- |
| 类型 kHeader/kBody/kSmall/kCaption | 14/12/12/11 | kFontTitle/kFontSmall/kFontSmall/kFontCaption | 相同 |
| 新增 kValue | 无 | kFontBody = 13 | 新增（字段值比标签大一档） |
| kRowHeight | 22 | kRowHeightBody = 22 | 相同 |
| kGroupHeaderHeight / kHeaderHeight | 18 | kRowHeightHeader = 26 | **不同** |
| kSectionSpacing | 10 | 共享常量保留 10；新增 kInspectorSectionSpacing = 12 | 新增，不改共享 |
| kAssetThumbSize | 64 | kAssetChipSize = 56 | **不同** |
| kDebugPreviewHeight | 180 | 120 | **不同**（main 侧已按新调试面板调过） |
| kFieldPadding | {4,2} | kFieldPadding = {4,2} | 相同 |
| kHairlineWidth / kFieldRadius / kHeaderRadius | 无 | 0.5 / 3 / 6 | 新增 |
| kAssetBlockHeight | 无 | 22*2+6*2+56 | 新增 |

## 处理

1. 生成器与 `EditorThemeTokens.inc` 留到对应屏重做时接入；不在本批引入无人读取的 token。
2. 先以 [b1-matrix.md](b1-matrix.md) 的控件缺口为主；theme 的可见差异随屏验收（每屏截图对比）再切换。
3. main 的 `kDebugPreviewHeight=180`、`kFieldPadding` 等新键保留，不允许整体覆盖。

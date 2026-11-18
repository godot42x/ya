# ui-authoring-workflow 当前状态

## 目标

以 `main` 为代码基线，分批找回 oldmain 的编辑器 UI 存量实现，再按设计稿逐屏重构 editor。
不整体合并 oldmain，不改基础架构。

## 基线

- 代码：`main`（`ac653763d`）
- 分支：`feat/ui-substrate`（worktree `ya-wt-assets`）
- 参考：`agent/uaw2` 的 UI/设计实现；oldmain 是功能来源，不是合并目标

## 批次（每批 0–10 commit，单批可验收）

| 批次 | 内容 | 状态 |
| --- | --- | --- |
| B0 | `.yaui` 槽位容错解析（canvas/box/content）+ 原示例恢复 + 单测 | 完成（247ba113e；1958 PASSED，editor 1 帧 exit 0，0 校验错误），已合入 main |
| B1 | 编辑器 UI 依赖审计（见 [b1-matrix.md](b1-matrix.md)）；实际先落 localization 基础：Core LocalizationManager + GUI LocalizedText + EditorLocalization | 完成（dc41039f6..d0a07e9a6；1972 PASSED，editor exit 0），已合入 main |
| B2 | 控件与 theme/tooling：B2a RTTI key function + UiWidgetSearch；B2b `ya_ui_to_html` + EditorTheme token 生成链（`8d607da15` / `87cb8cc7a`）；WrapPanel/TextOverflow/UIGeometry 仍待设计实际使用 | 完成（1978 PASSED，editor exit 0），已合入 main |
| D0 | 全编辑器设计板：扩展外壳/停靠/共享 chrome 词汇，出整块编辑器设计稿（见 [editor-design-inventory.md](editor-design-inventory.md)） | 待开始 |
| D1+ | 设计冻结后按波次重构：Shell+Dock → Shared chrome → Browser 类 → Property 类 → Viewport/其余 → Dialogs | 待开始 |

当前：B0–B2 已合入 main（本次合入 15 个提交）。下一阶段从 D0 开始：全编辑器设计板。

## 非 UI 找回（独立 track）

oldmain 的打包/渲染/wasm/gl/阴影等存量功能先做清单与差异矩阵，按产品优先级用独立分支推进，
不进入 editor 批次。

## 验收

每批：相关单测 + GUIWorkbench 场景 + `./ya run-editor HelloMaterial -- --exit-after-frame=1/30`
退出 0（GPU 改动）；完整批次跑 `./ya test --target ya`。

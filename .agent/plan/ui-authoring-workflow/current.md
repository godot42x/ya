# ui-authoring-workflow 当前状态

## 目标

以 `main` 为代码基线，分批找回 oldmain 的存量 feature，再做设计稿驱动的重构。
不整体合并 oldmain，不改基础架构。

**当前阶段（2026-11-18 起）**：编辑器重设计/重构（D0/D1+）暂缓，先把 oldmain feature 恢复完；
恢复批次 1–10 commit，合入前必须做 fuzz/对抗 review，差异过大时基于当前实现重写，不 cherry-pick 旧文件。

## 基线

- 代码：`main`（`dca216772`）
- 分支：`feat/oldmain-recovery`（worktree `ya-wt-assets`）
- 参考：`agent/uaw2` 的 UI/设计实现；oldmain 是功能来源，不是合并目标

## 批次（每批 0–10 commit，单批可验收）

| 批次 | 内容 | 状态 |
| --- | --- | --- |
| B0 | `.yaui` 槽位容错解析（canvas/box/content）+ 原示例恢复 + 单测 | 完成（247ba113e；1958 PASSED，editor 1 帧 exit 0，0 校验错误），已合入 main |
| B1 | 编辑器 UI 依赖审计（见 [b1-matrix.md](b1-matrix.md)）；实际先落 localization 基础：Core LocalizationManager + GUI LocalizedText + EditorLocalization | 完成（dc41039f6..d0a07e9a6；1972 PASSED，editor exit 0），已合入 main |
| B2 | 控件与 theme/tooling：B2a RTTI key function + UiWidgetSearch；B2b `ya_ui_to_html` + EditorTheme token 生成链（`8d607da15` / `87cb8cc7a`）；WrapPanel/TextOverflow/UIGeometry 仍待设计实际使用 | 完成（1978 PASSED，editor exit 0），已合入 main |
| D0 | 全编辑器设计板：扩展外壳/停靠/共享 chrome 词汇，出整块编辑器设计稿（见 [editor-design-inventory.md](editor-design-inventory.md)） | 暂缓（恢复优先） |
| D1+ | 设计冻结后按波次重构：Shell+Dock → Shared chrome → Browser 类 → Property 类 → Viewport/其余 → Dialogs | 暂缓（恢复优先） |

## 恢复批次

按 [oldmain-feature-recovery.md](oldmain-feature-recovery.md) 的候选顺序推进；每批 1–10 commit，先 review/fuzz 再决定 merge 或按当前实现重写。

| 批次 | 内容 | 状态 |
| --- | --- | --- |
| R1 | `EditorComponentUndo`：组件增删可撤销（oldmain 组件增删 undo 提交） | 已实现并合入 main（见 [fuzz review](../review/editor-component-undo-fuzz-2026-11-18.md)） |
| R2 | `EditorUiFindApi` + editor window tree resolver | 已实现并合入 main（见 [fuzz review](../review/editor-ui-find-fuzz-2026-11-18.md)） |
| R3 | `UIWrapLayout`/`WrapPanel` + `TextOverflow`/`UIGeometry` | 待审 |
| R4+ | Editor Debug / Render 设置 / audio preview / content browser / ActionMap / automation | 待审 |

当前：B0–B2 已合入 main；恢复阶段从 R1 开始。

## 非 UI 找回（独立 track）

oldmain 的打包/渲染/wasm/gl/阴影等存量功能先做清单与差异矩阵，按产品优先级用独立分支推进，
不进入 editor 批次。

## 验收

每批：相关单测 + GUIWorkbench 场景 + `./ya run-editor HelloMaterial -- --exit-after-frame=1/30`
退出 0（GPU 改动）；完整批次跑 `./ya test --target ya`。

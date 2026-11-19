# ui-authoring-workflow 当前状态

## 目标

以 `main` 为代码基线，按能力分批补齐编辑器/UI 功能缺口，再做设计稿驱动的重构。
不整体引入历史实现，不改基础架构。

**当前阶段（2026-11-18 起）**：编辑器重设计/重构（D0/D1+）暂缓，先把功能找回做完；
每批按 0–20 个提交的窗口推进，合入前必须做 fuzz/对抗 review，差异过大时基于当前实现重写。

## 基线

- 代码：`main`
- 分支：`feat/feature-recovery`（worktree `ya-wt-assets`）
- 参考：`agent/uaw2` 的 UI/设计实现

## 批次（每批 0–20 commit，单批可验收）

| 批次 | 内容 | 状态 |
| --- | --- | --- |
| B0 | `.yaui` 槽位容错解析（canvas/box/content）+ 原示例恢复 + 单测 | 完成（247ba113e；1958 PASSED，editor 1 帧 exit 0，0 校验错误），已合入 main |
| B1 | 编辑器 UI 依赖审计（见 [b1-matrix.md](b1-matrix.md)）；实际先落 localization 基础：Core LocalizationManager + GUI LocalizedText + EditorLocalization | 完成（dc41039f6..d0a07e9a6；1972 PASSED，editor exit 0），已合入 main |
| B2 | 控件与 theme/tooling：B2a RTTI key function + UiWidgetSearch；B2b `ya_ui_to_html` + EditorTheme token 生成链 | 完成（1978 PASSED，editor exit 0），已合入 main |
| D0 | 全编辑器设计板：扩展外壳/停靠/共享 chrome 词汇，出整块编辑器设计稿（见 [editor-design-inventory.md](editor-design-inventory.md)） | 暂缓（找回优先） |
| D1+ | 设计冻结后按波次重构：Shell+Dock → Shared chrome → Browser 类 → Property 类 → Viewport/其余 → Dialogs | 暂缓（找回优先） |

## 找回批次

按 [feature-recovery.md](feature-recovery.md) 的**窗口规则**推进：以本地有序台账为唯一顺序源（不入库），每批取一个 0–20 个提交的窗口整体 review，整理成可独立验收的小提交后看情况合并。

| 批次 | 内容 | 状态 |
| --- | --- | --- |
| R1 | `EditorComponentUndo`：组件增删可撤销 | 已实现并合入 main（见 [fuzz review](../review/editor-component-undo-fuzz-2026-11-18.md)） |
| R2 | `EditorUiFindApi` + editor window tree resolver | 已实现并合入 main（见 [fuzz review](../review/editor-ui-find-fuzz-2026-11-18.md)） |
| R3 | `UIWrapLayout`/`WrapPanel` + 按宽度测量/传播 + `TextOverflow` + expander 几何 | 已实现并合入 main；验证 1973 PASSED、editor 1 帧 exit 0、docs lint 通过（见 [fuzz review](../review/r3-wrap-text-fuzz-2026-11-19.md)） |
| R4+ | Editor Debug / Render 设置 / audio preview / content browser / ActionMap / automation | 按窗口顺序推进 |

当前：B0–B2、R1–R3 已合入 main；下一批按有序台账窗口推进。

## 非 UI 找回（独立 track）

打包/渲染/wasm/gl/阴影等存量功能按独立 track 推进，不进入编辑器批次。

## 验收

每批：相关单测 + GUIWorkbench 场景 + `./ya run-editor HelloMaterial -- --exit-after-frame=1/30`
退出 0（GPU 改动）；完整批次跑 `./ya test --target ya`。

# 下一能力批次：HUD、输入映射与本地化

用户最新优先级高于下文原验收建议：RPG现有实现未来整体重构，后续仅必要构建/启动，不再补齐玩法探针/打磨内容；优先引擎公共能力与资产/材质主线。下面保留源码依赖审计，不能把RPG玩法清单当作主线阻塞。

状态：2026-11-09 只读审核完成，patch 已备份，**未应用**。第二批最终验收与 checkpoint 必须先完成；不得重复应用第二批九笔。以下记录用于恢复执行，不是已完成能力。

## 顺序与边界

| 顺序 | 源提交 | 能力 | 关键依赖 / 处理 |
| --- | --- | --- | --- |
| 1 | c92ffe18b | LocalizationManager 与 locale.* | 保留第二批 GameplayScriptFunctions 的 audio/particles/physics 注册；含5个真实 manager 测试 |
| 2 | 4332e030e | world picking、synthetic pointer | AppLifecycle 同时保留 audio/physics2D 与两方向坐标映射；App.h accessor 不重声明 |
| 3 | a555e8c52 | 槽位缺键、Menu 重建与 detach | 无第二批 GUI 重叠；补重建/缺键测试 |
| 4 | 4ffb6c99a | Menu/nine-patch/geometry 脚本能力 | 依赖2、3；静态 menuScriptRows 未 erase，需就地修生命周期，不能只删说明 |
| 5 | 34db60f5b | HUD 与九宫格、UnitHp 标签 | 大 JSON 依最终树审阅；保留新 fade 探针的稳定对照 |
| 6 | d7ca578b0 | 鼠标战斗与真实探针 | 依赖2、5；新探针必须改用公共 rpg_control/./ya |
| 7 | 3a1bbe227 | 中文表数据化 | 只依赖1；需要内容加载/翻译端到端证据 |
| 8 | d9a5dd517 | 删除新增探针的死 helper | 折入6的最终实现，不独立提交 |
| 9 | b00da26d1 | 统一头顶文字/血条层级 | 必须在5、6之后；依赖已恢复的94d98文字修复 |

九笔源提交合成一个可验收 checkpoint；f41a7f76c/e4916ae9a 计划文字评审折入，不原样复制旧验收声称。若重排成更小批次，仍按5–10笔源提交验收，不能以每一行改动制造checkpoint。

94d98 已恢复，而1–8是它的祖先；本批属于逆序回填，不能误当普通无冲突顺序 cherry-pick。7fc Physics2D 精选闭包与本批无直接文件重叠。e664a52ca/2c896dcae 的多播/format/LocalizedText **不是前置**，后续另组能力闭包。

## 必须兑现的验收

- Manager5用例、GUI缺键/Menu重建和实际生命周期用例；不能拿已有Menu基础测试代替新路径。
- presentation映射应有正反 round-trip 与 ExplicitStretch/DPI 断言；仅鼠标点选不证明 worldToScreen。
- 移植 battle_mouse/kbd_main_flow 后跑真实HP变化、胜利回Camp；复跑battle_combat和camp_battle_loop，HUD Row/Action helper要跟实际文档匹配。
- 中文JSON实际加载与 locale.tr 端到端；Locale.refresh 仅点名六个UI，不能宣称全GUI响应式本地化。
- HUD/头顶标签截图人工review；没有自动像素断言就明确写人工。
- Menu脚本状态随widget/scene释放，测试侧先释放所有强引用再观察；当前静态表不是合理终态。

## 耐久证据

/Users/mark/.local/share/ya-agent-evidence/material-rebuild-20261109/rpg3-prepared.json 及 rpg3-<source>.patch；均为 prepared-not-applied。审核来自 history-auditor 固定 git show，未编辑源码、未跑构建、未拿变化中binary当版本证据。Lead在应用时仍逐文件review，不把成员审计当编译/运行结果。

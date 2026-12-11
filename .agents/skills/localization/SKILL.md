---
name: localization
description: 玩家可见文字的单一来源与服务边界：英文源串、平铺字典、`Locale.tr` / `Locale.register` 注册刷新与门禁。
---

# Localization

玩家可见文字的单一来源与服务边界。适用于 `Example/*/Content` 下的 UI 面板、对话、
任务、物品与提示文本。

## 责任边界

- **源语言是英文**：内容里只写英文字面量，翻译只存在于 `Content/Locale/<lang>.json`。
- **字典是平表**：键 = 英文源串，值 = 目标语言串；缺键时回退到键本身（英文），
  永远不回退到 `key.id` 之类的内部标识。键即源串，是刻意的选择。
- **一个服务**：引擎 `LocalizationManager`（`locale.*`）持有当前表；游戏侧只通过
  `Content/Scripts/Locale.lua` 访问，不直接调 `locale.*`。
- **渲染边界翻译**：数据（物品名、任务文案、对话脚本）保持英文；在真正写控件文本、
  世界文字或提示时调用 `Locale.tr`。

## 规则

1. 字面量只写英文；注释可以任何语言。玩家看不到注释，但看得到字面量。
2. 插值先翻译模板再拼数字：`Locale.tr("Level up!") .. " Lv " .. n`。
   **不要**把已拼好的句子丢进字典（"Level up! Lv 3" 不能作为键）。
3. 语言名用其自身书写（`中文` / `English`），不进字典——这不是翻译。
4. 新面板在 `onInit` 里 `Locale.register(self)`，并提供 `applyLocale()`。
   切换语言走 `Locale.applyAll()`：面板会重新读字典并重画动态文本。
   不要维护"要刷新哪些面板"的名单——历史版本是硬编码列表，新增面板会被漏掉。
5. 新增文案 = 英文字面量 + `Content/Locale/zh.json` 一条；两者缺一，门禁失败。
6. 从控制器推到面板的提示文本（例如 `hud:showHint("...")`）在面板边界翻译一次；
   控制器保持英文，避免同一句被翻译两次。

## 用法

```lua
--- @module game.ui.inventory
local Locale = require("game.locale")

function Script:onInit()
    Locale.register(self)          -- 让语言切换找得到这个面板
end

function Script:applyLocale()
    self.title.text = Locale.tr("Inventory")
    self:hint(Locale.tr("Press I to close"))
end

-- 动态文案：模板进字典，变量在外部拼
self.label.text = Locale.tr("Level up!") .. " Lv " .. tostring(level)
```

```json
// Content/Locale/zh.json
{
  "Inventory": "背包",
  "Press I to close": "按 I 关闭",
  "Level up!": "升级！"
}
```

## 验收

```bash
uv run --python 3.12 python Example/2DRpgPrototype/Tests/Automation/test_locale_text.py   # 字典齐全、内容无中文、自名白名单
uv run --python 3.12 python Example/2DRpgPrototype/Tests/Automation/settings_locale.py    # 面板内切语言，两条 E2E 之一
uv run --python 3.12 python Example/2DRpgPrototype/Tests/Automation/dialogue_page.py
```

门禁做三件事：`Locale.tr("...")` 的字面量必须在字典里；`showHint("...")` 的提示
必须在字典里；内容 Lua/JSON 的**字面量**里不允许出现 CJK（语言自名除外）。

## 已知边界

- 平表没有复数、性别、上下文变体；同一英文串在不同语境只能有一种译法。要突破时
  先升级键格式（例如 `panel.action.close`），并一次性迁移字典，不要两种键混用。
- 字体回退由 `font-rendering` 负责；本层只保证文本正确，不保证字形完整。
- 引擎编辑器自身的 chrome 走同一服务，但游戏内容的字典不覆盖编辑器文案。

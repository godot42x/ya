# D8 Lua 脚本资产化：延后，且必须由插件注册

状态：accepted（2026-11-15，决定延后）。相关：[D5](D5-extension-points.md)、[D6](D6-project-layout-and-registration.md)、[D7](D7-script-assets-and-sidecars.md)。

## 问题

脚本目前没有身份：`ScriptInstance.scriptPath` 是字符串，所以移动脚本要改场景、`check` 看不到“脚本被引用”、打包按目录整包复制脚本。理想形态与 [D7](D7-script-assets-and-sidecars.md) 一致：`.lua` 有侧车身份，场景用 `AssetRef<LuaScript>` 引用，`require` 按模块名查脚本资产索引。

代价：`LuaScriptComponent` 现在手写序列化，要改成反射条目；`.lua` 要建侧车；33 个脚本文件的内容要迁移。

## 决定

**延后**，不阻塞当前闭环（导入、材质、打包）。真要做时必须满足两条：

1. **类型由插件注册**：`LuaScript` 的 `AssetTypeDesc`、`LuaScriptRef`、侧车读写都由 Lua 插件通过 `AssetTypeRegistry`/`IAssetRefResolver` 的注册口登记，Core 不含任何 Lua 类型——这也是“资产类型可被下游扩展”的验收样板；
2. **模块名是名字，不是路径**：默认取脚本 basename（可被侧车 `settings.module` 覆盖），扫描保证唯一；名字里不得出现 contentDir；`require("Quests")` 查“名字 → uuid → 当前路径”。

## 当前欠账（延后期间存在，不是已完成）

- `scriptPath` 仍是字符串：移动脚本要改场景，`check` 不报“被引用的脚本缺失”；
- 打包按目录复制脚本，不走引用闭包；
- `AssetPath.Project/Engine` 返回拼写字符串，Lua 侧仍能看见虚拟形态。

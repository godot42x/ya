# D7 脚本也是资产：侧车给身份，引用按 uuid

状态：accepted（2026-11-15，目标形态；**实施延后**，见 [D8](D8-lua-script-assets-deferred.md)）。相关：[D2](D2-registry-index-boundary.md)、[D5](D5-extension-points.md)、[D6](D6-project-layout-and-registration.md)。

## 问题

`LuaScriptComponent` 手写序列化 `scripts[]`（运行时 Lua 句柄不能进反射），扫描器因此看不见脚本引用；上一版的做法是给组件加“JSON 引用收集器”`collectDeclarations(json, sink)`（提交 `aa44d3093`，已打回）——那是在给“脚本不是资产”打补丁：下一个手写组件再配一个收集器，收集器与组件序列化两份真相。

## 决定

脚本文件与别的资产一样有身份，像 Godot 给 `.gd` 生成 `.uid` 那样：

- `.lua` 注册成资产类型 `LuaScript`（扩展名 `.lua`），侧车按现有规则写在文件旁：`Foo.lua.ya-meta.json`，内容是 uuid（+ 将来的脚本设置），进 git；
- 引用类型 `LuaScriptRef` 走现有 `AssetRef`，线格式 `{uuid, hint}`；
- 场景里的脚本行是**反射字段**：`LuaScriptEntry{ LuaScriptRef script; bool enabled; int32 executionOrder; 属性覆盖 }`，组件用反射序列化 authored 行，live 句柄留在运行时旁表；
- 因此扫描器不需要组件分支，也不需要收集器；`scriptPath` 字符串与 `collectLuaScriptPaths` 一起消失；
- 内容迁移一次做完：所有 `scripts[].scriptPath` 改成 uuid 引用，被引用的 `.lua` 生成侧车。

## 判据

- 2DRpg 的 `.lua` 边数与声明数由侧车身份决定，不再依赖 producer 特判；`UnclassifiedPayload` 里不再出现 `LuaScriptComponent`；
- 删掉一个被脚本引用的 `.lua` 会让 `check` 报悬空（身份唯一）；
- 组件按反射往返：保存再打开，`enabled`/`executionOrder`/属性覆盖一致。

## 后果

不做 `FComponentJsonFacet::collectDeclarations`（方向取消）；`LuaScriptComponent::serializeCustom` 只保留运行时字段的处理或整段删除；`normalizeScriptPath` 只服务于运行时查找。

# 脚本 API 形状（待批准）

2026-12-09 定下的三条口径：默认「反射了就能导出」、预留 `UFUNCTION(BlueprintCallable)` 式的限制点（今天不做限制）、
今天没有反射代码生成这一步，按基线的做法走运行时注册。本文把它们落成可以开工的形状。

## 1. 归属：框架面在 `Framework/Script/`，Lua 是其下一个后端，应用侧只声明模块

今天的实情：`Framework/Script/Lua/` 已有 3135 行（`LuaScriptingSystem`、`LuaScriptBinding`、`LuaBackend`、
`LuaScriptLive`、`LuaScriptAssetRef`…），绑定是手写的。所以这不是从零建层，是给它加一个「反射驱动」的入口。

| 层 | 位置 | 放什么 | 不放什么 |
| --- | --- | --- | --- |
| 框架面 | `Framework/Script/`（新增，无 Lua 类型） | 模块注册（`YA_SCRIPT_MODULE`）、导出判定入口、实例生命周期钩子 | 任何 `sol::` / `lua_State` |
| 后端 | `Framework/Script/Lua/`（已有） | sol2 绑定、`LuaScriptingSystem`、资产与热重载 | 谁能被导出的判定 |
| 应用侧 | `Applications/*` 与各功能模块 | 各自声明自己的脚本模块，一行 `YA_SCRIPT_MODULE(...)` | 绑定实现 |

理由：判定与后端分开，将来加 Lua 之外的脚本后端（或不带 Lua 构建）时不用搬判定；
模块由声明方挂载，应用层不必知道绑定细节——这正是「framework 是框架、app 基于现状集成」。

## 2. 导出面：默认全开，限制点今天只是空宏

新增两个头，都在 `Framework/Script/` 的 `0_include` 下（本节用文字引用，避免指向还不存在的路径）：

- 一个导出策略头：`FunctionMeta`（反射侧的函数描述）+ `bool isScriptExportable(const FunctionMeta&)`，
  今天恒返回 true，可被用例替换；
- 一个导出标注头：`YA_SCRIPT_EXPORT(...)` 宏，今天展开为空，只为给将来的白名单留位置。

- 绑定遍历反射注册表时逐函数问 `isScriptExportable`；今天它返回 true，所以行为就是「反射即导出」。
- 将来要收窄，只改这一个函数与加宏，不需要动任何绑定代码。
- 手写的 832 行绑定**保留**：glm 这些基础类型本来就不是反射对象，反射导出是**增量**而不是替换。

### 注册方向：单向，C++ 注册，脚本只能调用

脚本层不自己注册函数，Lua 与 JS 也不能互相注册。唯一的权威是我们 C++ 侧的反射注册表：

```
C++ 反射注册表（唯一权威）→ 导出判定 → 各语言后端只是把同一份结果翻译成自己的表
```

也就是说，加第二个后端（JS）时新增的是「翻译器」，不是「第二份注册表」；两份注册表一定会漂移，
而这份唯一权威本身就是构建期就存在的对象，不需要脚本层再维护一份。

### 成员函数与重载（已定）

- **`self`**：两种调用都成立，因为 Lua 的 `:` 就是语法糖，第一个参数都是 self。绑定一个成员函数后 
  `obj:method(a)` 与 `obj.method(obj, a)` 天然等价，不额外做事、也不强制一种写法。
- **重载**：同名重载**直接报错**，在初始化期（今天没有代码生成，静态期做不到）。报错要具名：
  说出类型、函数名、以及两个冲突签名的来源，而不是「duplicate name」。判定放在导出判定那一处，
  与「谁能被导出」同一个单点，并配一个用例：注册两个同名函数 → 初始化失败且错误信息含两者名字。

## 3. 运行时注册，不做代码生成

启动期遍历反射注册表，动态建出 Lua 表与 `usertype`，照基线的做法。代价是启动期开销与没有静态检查，
收益是不引入生成链（今天全仓没有反射代码生成，加一条链的成本远大于收益）。

判据：一个用例——注册一个测试类型与函数，然后从 Lua 调到它并读到返回值。

## 3.5 源码既成事实：第 1 笔原本以为要新建的东西，一半已经有了

写提案时按「脚本层要新建」设想，实际查完 `Framework/Core/Scripting/`（1135 行，在现有 Core 目标里，不需要新目标）：

| 提案里以为要建的 | 实际状态 |
| --- | --- |
| 模块注册面 `YA_SCRIPT_MODULE` | **已有**：`registerModuleFunction(module, name, fn, argTypes)` + `forEachModuleFunction(visit)` |
| 反射→脚本的 `addMethod` 入口 | **已有**：`ScriptBindings.h` 的 `addMethod/addNativeField/addScriptBase` |
| 重名处理 | **已有但是 WARN**：`warnDuplicateFunction` 打一行 `keeps the first registration` 后继续；`addMethod` 遇到同名还会插一个空的 `rejected` 占位 |
| 导出判定 `isScriptExportable` | **没有**，这才是真正缺的那个单点 |
| 独立的 JSON API 表 | **已有**：`ScriptApiRegistry`（`registerFunction/invoke/buildCommandList`），重复名已打 ERROR |

所以第 1 笔缩成两件小事：**加导出判定单点**、**把重名从 WARN 改成具名失败**。
不再新建目标、不再另造模块注册面——已有的那两个就是落点。

## 4. 交付顺序（4 笔，每笔可单独验收）

1. 导出判定单点 + 重名改为具名失败（用已有的 `duplicateFunctionHook`，不新建注册面）+ 用例。
2. 反射 → Lua 的动态导出，自由函数先跑通 + 用例（Lua 侧真调到）。
3. 模块聚合接入 `LuaScriptingSystem`：应用侧用一个 `YA_SCRIPT_MODULE` 验证端到端。
4. 按需扩到成员函数与值类型（这一步不做，台账里对应的行保持 pending）。

## 5. 这解锁了什么

台账脚本线 18 条 pending 全卡在「API 面未定」。第 1–2 笔落地后，`280`（反射驱动的脚本 API 与 stub）
即具备开工条件；其余 17 条按生命周期/所有权/事件派发各自收敛，不并入同一提交。

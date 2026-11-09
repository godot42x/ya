---
title: 声明式脚本模块：注册顺序吃掉模块表
triggers: 声明式脚本模块注册受延迟反射队列影响——某类型未被先 flush 过就整块缺席（locale 消失、Lua 里 nil）；含复现配方、不变量落在注册处的修法、以及空表必须告警
domain: gameplay
---

# 声明式脚本模块：注册顺序吃掉模块表

## 症状

同一个 commit，在一个 checkout 里 `script_api_dump --check` 是 30 函数，在另一个 checkout 里是 25，
少的正好是 `locale` 整个模块（`tr`/`language`/`setLanguage`/`hasLanguage`/`loadLanguage`）。
游戏里表现为 `Lua onInit error: attempt to index a nil value (global 'locale')`。

## 排查：先排除环境，再怀疑代码

1. `./ya control status` + `ps` 确认没有活实例（否则 dump 会连到别的进程）；
2. 在已知良好的 checkout 上跑同一命令作对照（30 vs 25 就说明是树的问题，不是环境）；
3. `nm` 查 dylib：locale 的 `__ya_script_module_<line>` 与 `ExternalReflect<LocalizationManager>` 的 guard 符号都在，
   且 mtime 晚于源码 → **声明与反射都编进去了，只是注册时没生效**。

## 根因

引擎反射是**延迟队列**（`deferStaticInit` + `executeAll()`）。`registerDeclaredScriptModules()`
在遍历声明模块、对每个类型调 `forEachClassFunction(type, ...)` 时，如果该类型的 `real_init` 还没被
flush 过，函数表就是空的——**谁先 odr-use 过那个类型，谁才活着**。
于是“某次改动恰好调整了这个 TU 的注册顺序”就能让一个模块整块消失，而且没有任何报错。

（2026-11-06 更正：入队本身无条件发生——反射块的静态成员在镜像静态初始化时自己把 `real_init`
排进队列，不依赖谁 odr-use 过这个类型。当时真正缺的是“drain 先跑类型注册、再跑消费者”这个
顺序保证，所以才会时好时坏；修法见下，已经改到 drain 里。）

## 修法（不变量落在 drain 里）

`DeferredInitializerQueue` 现在分两条队列：`deferTypeRegistration`（反射宏自己入队）与
`deferStaticInit`（消费者）。`executeAll()` 先排空类型注册，再排空消费者工作，所以
`registerDeclaredScriptModules()` 只要 `executeAll()` 一次，不需要逐类型 ensure。

当时的临时修法是“在每个声明类型上先 ensure 再统一 flush”，方向对但把不变量留在了调用点：
`__ensure_reflection_registered()` 这个 API（以及 `FScriptModule::ensureReflection`）已经删除。
需要“现在就能看见所有类型”的地方只调 drain，不要给类型补注册调用凑合。

同时把失败变响：注册出 0 个函数就 `YA_CORE_WARN` 打出模块名 + 类型（反射未落地时退回 typeid 原始名）。
“静默空表”才是这次排查两小时的元凶。

## 复现配方（证明机制，而不是只证明结果）

临时注释掉 `AppBootstrap::initializeProcessCore()` 里那次进程级 `executeAll()`，其余不动：

- 修复前：live registry = 11 函数，`audio`/`particles`/`physics2D`/`locale` 四个声明模块全空，逐条 WARN；
- 同一 scratch order + 修复：30 函数，locale 五个齐全。

再用 gtest 固化：先 flush 再注册，仍要求每个声明模块有函数、locale 恰好 5 个。

## 连带的一条历史坑

`ScriptBindingTest.*` 的 5 个 `EXPECT_THROW` 用例与 `SceneSerializerTest.SkyboxCubemapPathsRoundtrip`
曾长期失败（“期望 `ScriptError`、实际抛出的就是 `ScriptError`”的身份不匹配，以及
`bad any cast` 序列化 `CubemapSource.files`）。它们在脚本面迁移（module 注册改为声明式 +
`argumentTypes` 由反射签名填充）之后**全部转绿**，且那两个测试文件只改了 API 名字、断言未放松。
结论：这两个失败不是测试写错，是注册/反射侧的半成品状态把它们暴露成了假失败；改动落地即消失。
排查这类“类型身份不匹配”的断言前，先确认二进制里注册的确实是期望的那一份。

# Script API stubs

Lua 作者面的函数清单与注解由**引擎注册表**生成，不手写、不另存一份。

## 单一事实源

- 注册表：`Core/Scripting/ScriptBindings`（`registerModuleFunction`）。
- 每个注册点自带文档：`{ .summary = "...", .params = {"name", "options"} }`，写在
  `GameRuntime/Script/GameplayScriptFunctions.cpp` 的注册语句旁边。
- 控制面出口：`script.apiList` 把注册表导出成 `[{module, name, params, types, summary}]`。
  Lua 与 JS 前端投影的是同一份注册表，所以这份清单对两者都成立。

## 产物（生成物，已随 RPG 项目入库）

三份文件都由注册表派生，改注册点后重新生成，不手改：

| 文件 | 谁写 | 用途 |
| --- | --- | --- |
| `Example/2DRpgPrototype/Content/LuaStubs/api.json` | `script_api_dump.py` | 引擎报告的原始清单 |
| `Example/2DRpgPrototype/Content/LuaStubs/ya_api.lua` | `Script/agent/ya_lua_stubs.py` | EmmyLua 注解（`---@meta`） |
| `Example/2DRpgPrototype/.luarc.json` | 手写 | 让 LuaLS 读 stubs，并声明运行时全局 |

## 用法

```bash
# 新增/修改脚本函数后：从活的注册表刷新两份产物
uv run --python 3.12 python Example/2DRpgPrototype/Tests/Automation/script_api_dump.py

# 校验：仓库里的产物是否与引擎一致（会启动一次运行时）
uv run --python 3.12 python Example/2DRpgPrototype/Tests/Automation/script_api_dump.py --check

# 纯离线校验：stub 是否与 api.json 一致、注册是否都有 summary
uv run --python 3.12 python Example/2DRpgPrototype/Tests/Automation/test_script_stubs.py
```

离线校验在 RPG 套件的 validation 组里（`validation:test_script_stubs`），不启动引擎。

## 库模块（推荐形态）

一个库就是**全是静态函数、且被反射**的类。声明一次模块名，里面每个 `YA_REFLECT_METHOD`
自动成为 `module.<name>`——没有注册行、没有包装函数、没有清单：

```cpp
namespace ya {
struct LocaleStatics
{
    static std::string language();                             // 自然签名
    static void        setLanguage(const std::string& language);
};
}

YA_REFLECT_BEGIN_EXTERNAL(ya::LocaleStatics)
YA_REFLECT_METHOD(language, .tooltip("The active language."))
YA_REFLECT_METHOD(setLanguage, .tooltip("Switches it.").params({"language"}))
YA_REFLECT_END_EXTERNAL()

// 静态库模块：provider 传 nullptr，反射块里的静态函数以 self = nullptr 调用。
// 还没有 YA_SCRIPT_MODULE 宏——等出现真正的生产消费者再加，不为宏而宏。
[[maybe_unused]] const bool localeModule = (::ya::script::declareScriptModule(
    ::ya::type_index_v<ya::LocaleStatics>, "locale", nullptr), true);
```

- 启动时 `registerDeclaredScriptModules()` 统一遍历模块表：反射里 `isStatic()` 的函数以
  `self = nullptr` 调 `Function::invoker`，参数按签名装箱、返回值拆箱；类型不符抛 `ScriptError`。
- `params` 只是**文档**（参数名在 C++ 里不可反射，编译期拿不到）：arity 与类型始终来自签名。
- 需要运行时的模块把 context 写成第一个参数，由 owner 槽注入（等价 UE 的 `WorldContextObject`），
  不是全局变量。
- **可选尾参**用 `.optional(n)` 声明：调用器按实参个数兜底，缺失位置默认构造（`T{}`）。
  因此只允许可与 `T{}` 等价的默认值（`= {}` / `= 0` / `= ` / `= false`）；非零字面量默认值
  必须留作显式参数，否则会静默变值。C++ 的默认实参不在函数类型里，反射看不到，所以数量要显式写。
- 新增函数 = 在同一个反射块里加一行 `YA_REFLECT_METHOD`；模块名不用再写一次。
- 需要运行时上下文的函数把 context 写成首参，由 owner 槽注入（等价 UE 的 `WorldContextObject`）；
  脚本实参不包含它。
- 试点尚未落地：`locale` 的目标形态是 5 个函数全部由反射表注册，`tr` 用 `.optional(1)`；
  可选尾参支持还没做，先做它再加 `locale`。

## 绑定层规则（内存安全）

反射调用器里的 `BoundArg` 持有 `std::optional<T> owned` 与 `T* view`：`view` 可能指向**它自己的** `owned`，
也可能指向脚本值（`ScriptValue` 内部字符串）。**它不能按值拷贝**——拷贝后的 `view` 仍指向源对象，源一销毁就悬空。

- 默认构造的兜底参数（可选尾参）**只能通过 `owned` 读取**（`view` 保持空），因为可选路径的 `? :` 会拷贝 `BoundArg`；
  曾经的写法把 `view` 指向自己的 `owned`，崩溃表现是 `EXC_BAD_ACCESS` in `_platform_memmove`（源地址近 0）。
- 任何新增“自引用/借用”类型都要先问：这条路径会不会按值拷贝它？会，就必须让读取回落到自有成员。

## 脚本导出 = 反射的子集（归属规则）

反射是全集；脚本导出只是**从全集里选一个子集**并给名字/文档。所以不存在“脚本绑定层”，只有**投影**。

- **写在类型自己那里**：引擎类型的投影块放在该类型的 `.cpp`（Godot 的 `_bind_methods()` 式），一个域一个类型一个文件；
  `GameplayScriptFunctions.cpp` 只留宿主回调与游戏自身入口。
- **禁止中央清单**：把某模块的绑定写进别人的 cpp，会让归属消失（本仓库踩过：audio 的绑定写进了 GameRuntime 的脚本文件）。
- **禁止脚本专用类型**：任何“只有脚本会调”的 `*Library`/`*Static` 都是错的。要暴露的能力必须先是引擎真 API，
  并且 **C++ 侧有调用方**（判据：说不出 C++ 调用者，就说明它不该存在）。
- **服务定位用引擎自己的方式**：子系统走 `X::get()`；`GameplayScriptContext` 只装宿主能力
  （切场景、存/读档、窗口→视口坐标映射、脚本宿主句柄），**不得**装 audio/render 这类引擎服务。
- **需要“当前场景”的对象**（物理/粒子/UI）由场景服务提供实例，不用宿主上下文中转；确需注入时用显式 provider。
- `YA_SCRIPT_MODULE_INSTANCE` 生成的是 **inline** 注册对象，可以安全地写进头文件；
  静态模块暂时用 `declareScriptModule(type, name, nullptr)` 显式声明，等有生产消费者再考虑
  宏拼写。但引擎公共头不要为了它去依赖脚本层——把块放在 `.cpp`。
- **投影块跟着它依赖的层走**：一个类型的方法若要用到别的模块的数据（`Scene::spawnSprite` 需要 scene-2d，
  `Scene::scriptOf` 需要世界脚本运行时），投影块与方法实现一起放在看得见这些依赖的那一层。
  `world` = `Scene` 落在 `Scene/Script/SceneScript.cpp`，**独立 target `ya-scene-script`**：
  它是叶子，scene-runtime 与 scene-2d 谁都不必依赖对方（particles 让 scene-2d 依赖 scene-runtime，
  把投影塞进任一侧都会成环）。类型本身仍是被投影的那个，模块名只有一次声明。
- **脚本面 = 模块类型的整个反射面**（无导出白名单）。克制放在反射那一刻：不打算给脚本调的
  方法不要反射。反过来，给脚本可见类型加一个反射方法**就是脚本 API 变更**——同一个提交里
  重新生成 `api.json` / `ya_api.lua`，并在协调表里记一笔归属。
- **声明类型会自动带进模块表**：`registerDeclaredScriptModules` 按反射签名填好 `argumentTypes`，
  所以 `module.fn(name, { ... })` 的值结构体参数与 stub 注解（`Vec3`/`string`/`FTextSpawnOptions`）
  都不用手写。

示例（`Audio/AudioSystem.cpp` 末尾）：

```cpp
YA_REFLECT_BEGIN_EXTERNAL(ya::AudioSystem)
YA_REFLECT_METHOD(playPath, .tooltip("Plays a one-shot sound by asset path.")
                       .params({"path", "options"}).optional(1))
YA_REFLECT_METHOD(stopAll, .tooltip("Stops every playing sound."))
YA_REFLECT_END_EXTERNAL()

YA_SCRIPT_MODULE_INSTANCE(ya::AudioSystem, "audio", [] { return &ya::AudioSystem::get(); });
```

路径解析、总线名映射、选项默认值这类**策略**下沉成引擎方法（`AudioSystem::playPath`），由 C++ 与脚本共用；
不用脚本层包一层。

## 绑定层规则（内存安全）

反射调用器里的 `BoundArg` 持有 `std::optional<T> owned` 与 `T* view`：`view` 可能指向**它自己的** `owned`，
也可能指向脚本值（`ScriptValue` 内部字符串）。**它不能按值拷贝**——拷贝后的 `view` 仍指向源对象，源一销毁就悬空。

- 默认构造的兜底参数（可选尾参）**只能通过 `owned` 读取**（`view` 保持空），因为可选路径的 `? :` 会拷贝 `BoundArg`；
  曾经的写法把 `view` 指向自己的 `owned`，崩溃表现是 `EXC_BAD_ACCESS` in `_platform_memmove`（源地址近 0）。
- 任何新增“自引用/借用”类型都要先问：这条路径会不会按值拷贝它？会，就必须让读取回落到自有成员。

## 库模块：先原地，再新建（且必须是真 API）

1. **能原地反射就原地**：`YA_REFLECT_BEGIN_EXTERNAL(ya::XxxManager)` + `YA_SCRIPT_MODULE_INSTANCE(ya::XxxManager, "xxx", [] { return &XxxManager::get(); })`，
   反射块放调用方（GameRuntime），Core 不背脚本命名。
2. 原地不行（要改名、要投影、要不同错误策略）时才建 `XxxFunctionLibrary`，并且**放在公开头里、可被 C++ 调用**；
   不要在图省事的 .cpp 里堆只用于反射的胶水类。
3. 返回容器（如 `std::vector<std::string>`）的方法不进脚本面：给 manager 加一个真实查询（`hasLanguage`）而不是把列表投影成字符串。

## 排查内存类崩溃

- release 构建的栈**展不开**（只有 `frame #0`）：`xmake f -m releasedbg` 带 dSYM 重建**运行时与工程模块同模式**再取栈；
- 仍拿不到帧时，按**反射绑定函数二分**（每次只绑一个方法），几分钟就能夹到具体绑定；
- 直接 `lldb -- <ya-runtime> --project <p>` 时第三方 dylib 会缺（`@rpath/libvulkan`、`libslang-compiler`），
  需从共享工作区的 release 目录软链到当前构建目录。

## 规则

1. 注册函数必须带 `summary`，否则离线校验失败——没有说明的注册等于没法写注解。
2. `params` 与 lambda 实际读取的实参对齐；`types` 只用于注解，运行时仍按类型索引校验。
3. 反射类型的参数（`FSpriteSpawnOptions` 等）会在 stub 里生成空 `---@class`，字段由 C++ 反射定义。
4. 不要手改 `ya_api.lua` / `api.json`；改注册点后重新生成。
5. 对象成员（`entity:getTransform()`、`Text2D.text`）来自反射，不在本清单内——编辑器对它们的
   提示依赖反射导出，属于另一层。
6. 文档是**工具数据**：注册点的 summary/参数名经 `YA_SCRIPT_DOC(...)` 进入构建，默认开；发布包用
   `xmake f --ya_script_doc=n` 编译掉（宏实参在编译期被丢弃，字符串不进产物）。关掉后
   `script.apiList` 不带 summary，刷新脚本会直接拒绝，而不是生成空注解。
7. 脚本方法用 `addMethod(Type, "name", binding)` 注册，名字就写在调用点。不为它引入
   token 字符串化宏：宏没有带来判据，只是把字符串藏到另一层，读代码时反而看不见脚本名。

## 相关 memory

- 声明式模块注册受延迟反射队列影响（某类型未被先 flush 就整块缺席、且静默）见
  `../../../memories/script_module_registration_order.md`。

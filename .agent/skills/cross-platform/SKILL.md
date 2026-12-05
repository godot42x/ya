---
name: ya-cross-platform
description: Windows (MSVC) 与 macOS/Linux (Clang) 之间的跨平台编译规则、DLL 导出与平台差异清单。
---

## 适用场景

- 在 Windows 与 macOS 之间切换开发设备，遇到另一台设备编译/链接报错
- 提交涉及公共头文件、结构体、类导出或平台 API 的改动前做跨平台自检
- 新增测试、示例或模块时确保两边都能编译链接

## 核心规则

### 1. Designated initializer 必须按成员声明顺序

MSVC 要求 `.field = value` 严格按 struct/class 成员**声明顺序**书写，乱序直接报
`error C7560: designators must appear in member declaration order`；Clang 只是警告，所以在
macOS 上"一切正常"，切到 Windows 才炸。

- 新增或调整结构体成员顺序时，同步检查所有使用点。
- 写聚合初始化时，字段顺序与声明保持一致，即使某个字段有默认值。
- 全仓检查：`rg -n -U '<Type>\{\s*\.label' -g '*.cpp' -g '*.h'`（按实际类型名替换）。
- 典型已踩坑：`BufferCreateInfo` 声明顺序为 `label, usage, data, size, memoryUsage`，
  测试里写成 `.label, .size, .usage` 直接 C7560。

### 2. 跨模块使用必须显式导出 API

Windows shared 构建需要导出跨模块使用的定义。宏选所属模块的 `YA_CORE_API`、`YA_RHI_API`、`YA_RENDER_3D_API` 等，由 xmake 模块定义注入，平台解析见 `Core/Api.h`。`ENGINE_API` 是历史聚合别名，新接口不依赖它。

- 类/结构体或自由函数使用所属模块导出宏并包含 `Core/Api.h`；检查 target 归属、源文件是否参与构建与 build/import 侧宏值。
- 嵌套类型的方法、静态成员和 TestAccess 路径分别核对实际符号，不仅检查外层类标记。
- `LNK2019/LNK2001` 也可能来自缺定义、错误依赖、签名或 ABI 不一致，不能仅凭“源码有定义”断言缺导出。
- 用 `dumpbin /exports <实际所属 DLL>` 与编译/链接行定位，不假定所有接口来自 ya-engine.dll。

POSIX 侧从 2026-11-29 起同样是“默认隐藏、显式导出”：`ya_std_module()` 给所有 shared 模块加 `-fvisibility=hidden -fvisibility-inlines-hidden`（monolith 与 Windows 不加），`YA_API_EXPORT` 解析成 `visibility("default")`。漏标注不再只是 Windows 问题，macOS/Linux 的消费者会直接链接失败。

- 判据是消费侧链接错误（`Undefined symbols ...`），按错误补标注后重建即过；不要靠人眼扫公开头。
- 头里的宏不等于符号可见：定义写在 unity 块里、早于头声明时属性落不到符号上，定义行也要写宏。
- 交付前跑 `./ya lint --only export-contract`：按镜像比对导出表与 allowlist，多导和少导都判红；`--update` 是评审动作（diff 就是 ABI 变化），不要为了让门禁变绿直接跑。
- 门禁扫 `build/*/*/release` 下所有 `libya-*.dylib`：改名或删除 target 后遗留的旧 dylib 会以 `no table` 判红，先删旧产物再判，不要改表。

### 3. class/struct 前向声明必须与定义一致

MSVC 对 `class` 与 `struct` 生成**不同的修饰名**。前向声明关键字与定义不一致时，同一
函数在不同 TU 里被 mangle 成不同符号，链接报 LNK2001（伴随 warning C4099）。

- 前向声明与最终定义保持相同关键字：定义是 `struct App` 就写 `struct App;`，
  定义是 `class Event` 就写 `class Event;`。
- 看到 `warning C4099: type name first seen using 'struct' now seen using 'class'`
  立即修正，不要当噪音忽略。
- 已踩坑：`Module.h` 里 `class App;`（实际是 `struct ENGINE_API App`）、
  `struct Event;`（实际是 `class ENGINE_API Event`），导致 `HelloMaterial.dll`
  `onAttach/onDetach` 链接失败。

### 4. 不使用 POSIX-only 头

Windows 没有 `<unistd.h>`、`<arpa/inet.h>`、`<netinet/in.h>`、`<sys/socket.h>`、
`<sys/select.h>`、`<sys/time.h>`；POSIX 名称和 Winsock 类型/初始化规则也不同；不要把相似名称当作可直接互换。

- 网络代码：优先用引擎已依赖的 asio（`AppAutomationControlService` 就是 asio 实现），
  不要在测试/模块里裸写 POSIX socket。
- 进程 ID：Windows 用 `<process.h>` 的 `_getpid()`，其余平台 `getpid()`，包一层小函数。
- 全仓检查：`rg -n "unistd|arpa/inet|sys/socket|sys/select|netinet|ssize_t" Engine Test Example`

### 5. MSVC 预处理器与 __VA_OPT__

`__VA_OPT__` 需要 MSVC 开启 `/Zc:preprocessor`；xmake 的
`add_cxflags("/Zc:preprocessor")` 会被 auto-ignore 策略静默丢弃，**必须写
`{ force = true }`**，否则编译报 `C3861: '__VA_OPT__': identifier not found`。

```lua
add_cxflags("/Zc:preprocessor", { force = true })
```

### 6. 其他 MSVC 差异

- 无变长数组（VLA）。
- `std::format` 的 `basic_format_string` 在 MSVC 是立即函数，宏展开出来的非常量格式串
  会报 C7595；宏里用 `__VA_OPT__` 时格式串必须是字面量。
- `/utf-8` 编译选项已在根 `xmake.lua` 全局开启，新目标不需要重复加。

## 切换设备后的处理流程

1. `./ya cfg` 刷新本机配置（MSVC 工具链、包缓存不同）。
2. 用 `./ya b <受影响目标>` 收集并分类报错，再按影响范围扩展验证。
3. 按错误分类对照本 skill：
   - `C7560` → 规则 1
   - `LNK2019/LNK2001` → 规则 2 / 规则 3（用 dumpbin 区分）
   - `C1083 cannot open include file` → 规则 4
   - `__VA_OPT__` / `C3861` / `C7595` → 规则 5
   - 其余 → 规则 6 或查 `ya-build`
4. 收尾运行相关目标与测试，必要时扩展到全量；报告实际平台和未验证的平台，不推断跨机通过。
5. 若修复涉及公共头/导出/xmake 配置，把新坑补回本 skill 或 memory。

## 专题细节（按需展开）

| 什么时候读 | 文件 |
| --- | --- |
| 补导出宏、判断 target 该 shared 还是 static、导出表判红 | [references/exports.md](references/exports.md) |
| 遇到 C7560 之外的 MSVC 严格模式错、标准库深处的报错 | [references/msvc-strict.md](references/msvc-strict.md) |
| 首次在新机器上构建、Permission denied、xmake 状态损坏 | [references/windows-build.md](references/windows-build.md) |
| 怀疑画面不对、要取证渲染差异 | [references/skybox-verification.md](references/skybox-verification.md) |

## 相关 skills

- `ya-build`：构建、目标、shader 生成、测试入口
- `cpp-style`：代码风格与类布局（跨平台规则之外的部分）
- `code-review`：通用审查；崩溃诊断转 debug-review
- `windows_dll_boundary` memory：DLL 边界上的单例/注册表/状态分裂问题

## 变更约束

1. 跨平台修复保持最小改动，不混入无关重构。
2. 生成文件不直接改；问题来自生成链时回到生成规则修。
3. 优先选择引擎已有抽象（asio、所属模块 API 宏、明确所有权的指针），不平行造新接口。

## 退出条件

- 受影响平台的构建、链接和测试有证据；无法验证的平台明确列出
- 公共头改动遵循导出与声明顺序规则
- 新踩的平台坑已回写本 skill 或 memory

## 相关 memory

- `../../memories/windows_msvc_compile_portability.md`：Windows / MSVC 编译可移植性故障清单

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
- 门禁按宿主扫 `build/*/*/release`：Windows 是 `ya-*.dll`，macOS 是 `libya-*.dylib`，Linux 是 `libya-*.so`。改名或删除 target 后遗留的旧镜像会以 `no table` 判红，先删旧产物再判，不要改表；Linux 尚无专属表时回退读同名 `.dylib.txt`。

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

### 7. 平台代码落在 Os/ 封装层，不落在调用方

跨平台是**预设**，不是事后给 macOS 代码补一层 Windows 分支。判据看形态，不看能不能编过：

- 平台类型（`DWORD`、`HANDLE`、`HMODULE`、`WINAPI`、`LPCWSTR`）与平台函数只出现在
  平台封装文件里（`Framework/Core/Os/` 的 `File` / `OsProcessLock` / `OsMemory` /
  `InstanceRegistry`），上层拿到的应该是自己定义的形状。已经有 `Os::readFile`、
  `OsMemory` 这类现成入口，用它们，不要在业务文件里内联 `_aligned_malloc` + 自建表。
- 分支形态是 `#if defined(_WIN32) / #elif defined(__APPLE__) / #else`，不是把某个平台当
  "正常"、其余的靠 `#if !defined(_WIN32)` 或 `#if defined(__APPLE__)` 掉进默认分支。
  负向守卫只允许出现在"这个能力在该平台本来就不存在"的地方，并且要在同一层写下空实现，
  调用方不必知道平台（对照 `GUIWindowChromePlatform.h` 的 `#if __APPLE__ / #else inline`）。
- 一个能力只有一份实现文件（`*.mm`/`*_win32.cpp`），它对外声明的头就要么平台无关、
  要么整份包在平台宏里；调用方各自写 `#if` 等于把平台事实泄漏进了上层。
- 第三方库的**文件名 API 是平台相关的**：`stb_vorbis_decode_filename` / `stbi_load` 走的是
  窄 `fopen`，非 ANSI 代码页的路径在 Windows 上打不开。用 `*_memory` 形式，字节先经 VFS 读进来
  （见 `check_vfs_file_io`，它已经把这两族的文件名入口列为违规）。
- 申请/释放这类跨堆语义（`_aligned_malloc` 必须配 `_aligned_free`）不能靠查表兜底：
  表满之后就是跨堆释放。
- 架构专属 intrinsic（`_mm_pause`、`__builtin_ia32_*`、`<immintrin.h>`）必须被 x86 宏守卫；
  `#if defined(_MSC_VER)` 不是架构守卫。`./ya lint --only arch-boundary` 会在提交前拦住。
- 平台头文件与平台 API（`<windows.h>`、`<unistd.h>`、`LoadLibrary`、`getpid`、`_aligned_malloc`）
  必须落在平台守卫或 `Framework/Core/Os/` 封装里；`./ya lint --only platform-boundary` 拦缺守卫。
- `#include` 的大小写必须与仓库实际文件名一致，路径分隔符只能用 `/`。Windows/macOS 默认
  不区分大小写，写错在两边都能编，换到大小写敏感的文件系统才报"文件明明存在却找不到"。
  引号 include 会按源文件相对路径和各级 `0_include` 公共根解析；`./ya lint --only include-case`
  同时扫描 xmake.lua 的 `includes()` 和 C++ 源。
- 生成物里的源码摘要按规范化文本计算，不要直接 hash working-tree 字节：Windows checkout
  的 CRLF 与 macOS 的 LF 会得到不同摘要，`--check` 在两端各红一次。先
  `read_text(encoding="utf-8")`（universal newline）再 `encode`。

### 8. 不要在本 checkout 上试其他平台的配置

`xmake f -p macosx` 在本仓库里不会产出 macOS 二进制，只会把
`.xmake/windows/x64/xmake.conf` 改写成 `plat=macosx / arch=arm64 / toolchain=clang`，之后
Windows 构建会改用 PATH 里的 LLVM clang 并在第一个包上失败。`xmake f -P <dir>` 的 `-P`
必须放在**最后**（见 `Script/ya_tools/build/workspace.py:pin_tail`）：放在子命令选项前面时
xmake 仍从当前目录向上找项目，于是配置的是外层仓库。

### 9. `add_deps` 只给链接路径，不等于模块会被加载

Windows 只有在可执行文件**实际导入**某个 DLL 的符号时才会加载它；`add_deps("ya-x")`
但代码只使用该模块头文件里的 inline 内容时，导入表里没有 `ya-x.dll`，DLL 的静态初始化器
（importer、asset type、resolver 等注册器）全部不会执行。macOS/Linux 的链接器同样可能
省略未引用的 dylib，这类测试在两边都可能假绿或换平台才红。

  - 模块里的注册器不能只靠一个无人引用的 TU 静态对象，也不能为它新增公开的
    `YA_X_API installXxx()`：声明放模块内部头（`0_include/<Module>/*Internal.h`，不加导出宏），
    由模块的真实初始化入口调用（例如 `AssetManager::get()` 的构造）。这样既不依赖链接器
    保留静态初始化器，也不把内部接缝变成 ABI 契约；`export-contract` 会拦住误加的导出宏。
  - 闭包测试若断言"模块自己注册了类型/解析器"，必须走该模块的真实入口，让测试二进制
    真的导入 DLL（例如 `AssetManager::get()`、`LuaScriptBackendScope`）；不要用 `add_deps`
    代替，也不要为测试加一个 test-only install 钩子。
- 判据：`llvm-readobj --coff-imports <test>.exe` 的 DLL 列表里应出现被测模块；没有就是
  测试根本没加载它。

同一台机器的 xmake 包缓存是全局共享的。即便在临时目录里探测，`xmake f -p macosx` 也会把
`%LOCALAPPDATA%\.xmake\cache\packages\<版本>\...\source\build_*` 里的 CMake 缓存写成
`CMAKE_SYSTEM_NAME=Darwin`；之后 Windows 重装同一个包会报
`clang: error: unsupported option '-arch' for target 'x86_64-pc-windows-msvc'`。恢复方式是删掉
对应包的 `source/build_*` 与 `installdir.failed` 后重装，不要为此清空整个包缓存。

结论：`xmake f -p macosx` 成功不是 macOS 可构建的证据。Windows 上的 xmake 没有 Apple SDK
和 Apple libc++，会静默链出 PE 文件。真正要在 Windows 上验证 macOS，需要 macOS 真机/CI
(`macos-14` arm64)，或者自己搭 osxcross + Xcode SDK；在此之前只把 lint 当作早期拦截。
要试探测，请复制 `xmake.lua` 到独立目录，用 `xmake f ... -P <dir>`（`-P` 最后），并把
`XMAKE_PKG_CACHEDIR` / `XMAKE_PKG_INSTALLDIR` 指到该目录下。
- 平台能力不能靠"默认值"表达。xmake 的 `set_default` 在 check 时就写进配置，
  `get_config` 之后永远不是 nil —— 平台规则要写在函数里（`ya_stacktrace_model()`），
  选项值留一个 `auto` 之类的中性值。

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
| 想给 macOS 加构建/测试门禁、评估 CI 成本 | [proposal/macos-ci.md](../../proposal/macos-ci.md)（当前暂缓） |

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

# MSVC 严格模式：只在 Windows 上出现的编译错

Clang 把这些当警告或干脆不问，MSVC 直接拒绝。每一条都对应一次真实的构建失败。
C7560 已在根 `xmake.lua` 用 `-Werror=reorder-init-list` 把 Clang 的警告提升为错误，
所以这一条不再需要等到 Windows 才暴露；其余条目仍可能只在 MSVC 出现。

## 工程级 NOMINMAX

<windows.h> 把 min/max 定义成宏，之后任何 std::max / std::min 都变成语法错。
它必须是**工程级全局 define**：只加在聚合 target 上时，ya-game-runtime 这类独立 target
拿不到，它自己的 std::max 照样炸。

## 指定初始化器按声明顺序（C7560）

.field = value 必须严格按成员声明顺序书写。典型：ImageResourceCreateInfo 里
layerCount 声明在 mipLevels 之前，先写 mipLevels 就报
error C7560: designators must appear in member declaration order。

根 `xmake.lua` 的 `-Werror=reorder-init-list` 让 Clang 也在乱序时失败；MSVC 仍然是 C7560。
调整结构体成员顺序时同步检查所有使用点。

## move-only 成员要显式声明

持有 unique_ptr、观察者 token 的类，隐式拷贝不存在，但 MSVC 会去实例化
unordered_map / list 的拷贝赋值，报错落在标准库深处。规则放在 public: 之后：
默认构造与移动 default，拷贝 delete。unordered_map::operator[] 换成 try_emplace。

## path::native() 在 Windows 是 wstring

与 char 字面量比较直接编译失败，用 generic_string()。

## 平台独有的修饰键 API

isMetaPressed() 只有 __APPLE__ 下有。跨平台用 isPrimaryModifierPressed()
（macOS 是 Cmd，其余是 Ctrl）。GUIApplicationMenu.h 整个是 __APPLE__-only，
调用点要加 #if。

## 没有 PDB 就没有准确符号

mode.release 默认不产出调试信息，崩溃栈里的函数名会退化成“最近的导出符号”，
看起来像调用了某个完全无关的函数。**排查崩溃前先确认有没有 PDB**，
否则会顺着假名字查错方向。

## 编译器内建不对等

`__builtin_ia32_pause`（GCC/Clang）在 MSVC 没有对应符号，MSVC 只有 `_mm_pause()`
（`<intrin.h>`）。这类内建的守卫常常写成 `#if defined(__x86_64__) || defined(_M_X64)`：
**MSVC x64 会定义 `_M_X64`，于是它走进只有 GNU 认得的那个分支**，报 C3861 未定义标识符。
守卫对了，分支里选的实现是错的——判据是编译器而不是架构。

同一类还有 `asm volatile`（见编译屏障）与后面提到的 `__VA_OPT__`。

## 判据速查

| 报错 | 去看 |
| --- | --- |
| C7560 | 指定初始化器顺序 |
| C2440 + sol::error | 库版本漂移，见 ya-build 的依赖锁定 |
| C2059: syntax error: 'volatile' | asm volatile 是 GCC 扩展，见编译屏障 |
| C3861 + 架构宏命中 | 编译器内建不对等（上面一节） |
| C1083: cannot open include file | POSIX-only 头 |
| 标准库深处报错 + unique_ptr | 显式 move-only 语义 |

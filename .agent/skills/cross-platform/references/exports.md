# 导出契约：Windows 必须显式 dllexport

跨模块使用的每一个符号都要有出处。macOS 走 Mach-O 的默认可见性时漏标可能侥幸链接，
Windows 上不会：消费方拿到 `dllimport` 引用，而导出方一个符号都没给。

## 一个导出宏只属于一个 target

`ya_std_module(<MACRO>)` 同时给本 target 加 `<MACRO>=YA_API_EXPORT_BUILD`，并以
`interface` 传播 `<MACRO>=YA_API_EXPORT_IMPORT`。两个 target 共用同一个宏时，后者拿到的
import 值会覆盖自身的 build 值，该 DLL 导出 0 个符号。

现役划分：`YA_GUI_API`(widgets) / `YA_GUI_HOST_API` / `YA_GUI_COMPOSE_API` /
`YA_GUI_TOOLING_API`。新增 shared target 时给它自己的宏，不要借邻居的。

## 嵌套类型不继承外层类的 dll 接口

`Outer::Inner` 是独立类型，外层的导出宏对它无效，需要自己标。
已踩：`UIMenu::FItem`、`ScriptApiRegistry::Error`、`EnvironmentLightingProcessor::SceneWork`。

## 类的实现必须在声明它的模块里

一个 DLL 无法导出另一个 DLL 里类的 vftable 与析构。声明在 `ya-rhi/Core`、实现却编进
`ya-rhi-backend-common` 时，消费侧链接失败。
已移回：`Texture`、`IFrameBuffer`。

## 内联 `= default` 的析构不进导出表

头里写 `virtual ~I() = default;` 会在每个消费 TU 内联展开，DLL 从不导出派生类
scalar deleting destructor 需要的符号。跨 DLL 使用改为出线定义。
已改：`IAssetSlotSource`、`Text2DComponent`。

## 只做实现、不对外暴露 API 的 target 应为 static

`ya-resource-loader` 没有自己的 API 却按 shared 编，还带了个用不上的导出宏。
判据：没有公开头、没有导出宏的 target 就是 static。

## C 单头库没有导出宏，跨不了 DLL

stb_image 是一份 `.c` + 头，没有导出注解。使用者各自编译实现，并把它排除在 unity
批次外（`add_files("**.cpp|STB.cpp")` + `unity_ignored`），否则头被 include 两次就重复定义。

## 判据与工具

- 消费侧报 `Undefined symbols` / `LNK2019`：按错误补标注，不要人眼扫公开头。
- 头里的宏不等于符号可见：定义写在 unity 块里、早于头声明时属性落不到符号上，定义行也要写宏。
- 区分“缺导出”和“缺依赖”：用 `dumpbin /exports <实际所属 DLL>` 与编译/链接行定位，
  不假定所有接口来自 ya-engine.dll。
- 交付前跑 `./ya lint --only export-contract`：按镜像比对导出表与 allowlist，多导和少导都判红。
- 表的生成不是人手动作：`xmake.lua` 的 `after_build` 在本镜像重链后自动 `--update --image <path>`，
  并把增删行打进构建日志。触发条件是镜像 mtime 变了（stamp 在 `build/*/release/.export-contract/`），
  所以没重链的构建不 spawn 进程。这与“评审 diff 就是 ABI 变化”不冲突：钩子只保证表不会过期，
  提交前仍要在 `git diff` 里读那几行。只重写单张表：`--update --image <path>`。
- 表按符号类别分节（`# --- vtable (32) ---` / `rtti` / `init guard` / `vcall thunk` /
  `static data` / `function`）。分节行是注释，`read_table` 丢弃所有 `#` 开头的行，
  所以**换节不是契约变更**，也无从增加或删除符号。看“这个模块导出了哪些 vtable”直接跳到
  那一节，不用在近千行成员函数里找。

## 平台差异

macOS/Linux 从 2026-11-29 起同样是“默认隐藏、显式导出”：`ya_std_module()` 给所有 shared
模块加 `-fvisibility=hidden -fvisibility-inlines-hidden`（monolith 与 Windows 不加），
`YA_API_EXPORT` 解析成 `visibility("default")`。漏标注不再只是 Windows 问题。

Windows 镜像与 macOS 镜像的符号集本来就不同（Microsoft ABI vs Itanium ABI），导出表的基线
因此按镜像后缀分开存放（`Script/ya_tools/checks/export_contract/` 下每个镜像一份），
判据都是“导出集合与基线一致”。

## 表按构建目录树隔离

基线按**在哪次构建**产出来隔离，而构建目录本身已经说了这件事。xmake 把每个 configure
铺成 `build/<platform>/<arch>/`（`build/windows/x64`、`build/macosx/arm64`、
`build/linux/x64`），镜像的路径因此自带平台与架构，扩展名自带 ABI。`export_contract/`
照着长，一个 ABI 一片叶子：

```
export_contract/
  windows/x64/msvc/*.dll.txt
  macosx/arm64/itanium/*.dylib.txt
  linux/x64/itanium/*.so.txt        # 还没有，Linux 上跑 --update 才有
```

叶子路径由镜像自己的路径推导（`table_path()` ← `build_tree()`），不是配置项、也不靠正则
去猜。**隔离就是路径本身**：Windows 的 run 没有 `macosx/arm64` 这片叶子可写，反过来也一样，
所以不需要一条“你得记得别跨平台改”的规矩。

构建根目录**不写死成 `build`**：`build_root()` 从 `.xmake/*/*/xmake.conf` 的 `builddir` 读，
与 `build/cache.py` 决定对象缓存位置用的是同一个来源。checkout 可以配成别的名字，写死就会
一张镜像也找不到——或者更糟，找到另一套 configure 的残留。

同理 `build_dir()` 不用 `*/*/release` 通配，只取 `<builddir>/<host platform>/<host arch>/
release`：一个 checkout 里可能躺着别的机器的 configure（真实的例子：这台 Windows 上就有
一份 `build/macosx/arm64` 的残留），通配会让它拿别人的镜像判自己。

### ABI 家族只有两个，不是三个

macOS 与 Linux 都是 Itanium：`c++filt` 解名、`vtable for X`、guard variable、thunk 写法
一致，同一个分类器就够。Windows 是 MSVC。家族从**镜像**判断（`abi_family()`：`.dll` →
MSVC，其余 → Itanium），不是从宿主判断。叶子目录里 `msvc` / `itanium` 这一段就是这个值。

### 但同家族不等于同一套符号

1. **平台**：公开头里有整块 `#if __APPLE__` 的导出 API（`GUIApplicationMenu.h` 整个
   `YA_GUI_HOST_API` 都在里面），这些符号一侧根本没有。叶子的第一层挡住它。
2. **标准库**：这是**构建选择**，不是平台属性。Linux 上 clang 多数发行版默认 libstdc++、
   `-stdlib=libc++` 才是 libc++，gcc 永远 libstdc++；macOS 只有 libc++。libc++ 写
   `std::__1::`、libstdc++ 写 `std::__cxx11::`，同一个函数没有一个字符相同（现役 dylib 表
   5894 行里 1035 行是前者、0 行后者）。**这一层目前没有独立叶子**：一个 `linux/<arch>/
   itanium` 叶子记的是那台机器当次 configure 的 stdlib。真要同时维护两套，加一层
   `itanium-libcxx` 即可，路径方案的扩展点就在这儿。
3. **编译器版本与 flag**：各工具链自己决定哪些 inline 成员进 COMDAT。这一层连“同平台
   同 stdlib 的两台机器”之间都可能不同——这正是“每台机器生成自己那份、只 check 自己这份”
   的理由，而不是试图做一份通用基线。

### 读取时的一致性校验

叶子隔离挡住“写错地方”，`check_dialect()` 挡住“写对地方但内容错了”：`.dll` 表第一列必须是
MSVC 修饰名（`?` 开头），`.dylib` / `.so` 必须是 Itanium 名；表首行的镜像名还要与正在判的
镜像一致（复制/改名过来的表仍然能解析，所以必须显式核对）。今天的 82 份表全部满足。

### 没有叶子的平台

从没跑过这个工具的平台没有基线，正确状态是“没有表”。`--check` 报红，`--update` **拒绝**
凭空补一张（只有人为点名 `--update --image <path>` 才写）。要新增一份基线，在那台机器上
生成、逐行读符号、再提交。

## 历史教训

最初的 check（`5e27fae14`，221 行）是纯 macOS 的——里面 `sys.platform`、`win32`、`.dll`
一次都没出现。Windows 支持是后来在同一个文件里加的，于是“读哪个镜像”和“能不能写这张表”
长期混在一起，直到 2026-12-08 出了两件事：

- `a84a5bde6` 给 `libya-foundation-core.dylib.txt` 加了 7 行 macOS 从没导出过的符号
  （Logger / LogCensus / OsEventPump），来源是 Windows 读到的 API 面反推。
- `a8b006c6d` 给 40 张 dylib 表做了纯文本分节重排（符号集未变，可复现：把前一版正文按
  同一分类器重新分组，40/40 逐字节一致），并顺手加了 `.so → .dylib` 的借用回退。

处理：`.so` 回退删除；那 7 行删除，表回到最后一份真机产出的 525 行；40 张重排保留（格式
对、符号集等于真机基线）；表从平铺迁进 `build` 形状的目录树。教训是**隔离不要靠纪律**：
让错误的路径根本不存在，比写一条“不要跨平台改”的规矩更可靠。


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
  `--update` 是评审动作（diff 就是 ABI 变化），不要为了让门禁变绿直接跑。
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

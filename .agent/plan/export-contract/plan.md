# 符号导出契约

目标：**默认隐藏、显式导出**。谁要把符号给别的镜像用，就在声明上加该模块的 `YA_*_API`；
漏标注由链接器在消费侧报错，不靠人眼与自觉。

## 现状（2026-11-29 实测）

- `Engine/Source/Framework/Core/0_include/Core/Api.h`：Windows 侧已经正确（`YA_SHARED` + `YA_MODULE_BUILD` 决定
  `dllexport`/`dllimport`）；**POSIX 侧 `YA_API_EXPORT` 是空的**，所以除 Windows 外这层标注是装饰。
- 可见性默认值来自 xmake 的 mode 规则：binary 隐藏、shared 不隐藏。于是 dylib 导出全部符号，
  标注与否不影响结果。实测 `libya-rhi.dylib` 定义导出 565 个符号，而 `YA_RHI_API` 标注只有 31 处。
- 后果（已发生两次）：跨镜像 RTTI 不一致（typeinfo 本来就没导出，动态转换拿到 nullptr）、
  `std::type_index` 键失效；这些不是两件事，是同一件事的两种表现，而正确做法是“这个类被导出”。

## 机制

1. 让标注变成真的：POSIX 上 `YA_API_EXPORT` = `__attribute__((visibility("default")))`。
2. 默认隐藏：所有产出 shared library 的目标加 `-fvisibility=hidden -fvisibility-inlines-hidden`，
   于是未标注的符号不进导出表。
3. 消费侧自然判红：另一个镜像用到未标注符号时**链接失败**并打印 `undefined symbol: …`，
   那条错误指向需要补标注的声明——这就是“编译器引导的机械修补”，不需要逐个人工审查。
   （注意：编译器不会直接警告“你漏了导出宏”，报错的是链接器；Windows 上是 unresolved external。）
4. 产物级门禁：构建后对每个 dylib 比对“实际导出集合”与“期望集合”，两者不一致就红；
   期望集合由标注生成或人工 allowlist 维护。这条覆盖链接器看不到的两种情况：
   漏标注但恰好没人引用（不会报错，但导出表少了一个本该有的符号）、以及悄悄多导出。

## 分阶段

| 阶段 | 内容 | 验收 |
| --- | --- | --- |
| E1 | `YA_API_EXPORT` 落成真属性；core 目标翻成默认隐藏；补齐 core 的标注 | core 构建 + 全量测试绿；core dylib 导出表 = 标注集合 |
| E2 | rhi 同样处理（与 GL 移植协调顺序，避免同改公开头） | 同上 |
| E3 | gui / render / game-runtime / 其余模块 | 同上 |
| E4 | 导出表门禁进 lint，Windows 侧由 CI 的链接错误兜底 | 门禁可判红、可解释 |

## 规则

- 公开头里凡是别的镜像会引用的类型/函数/静态成员，必须带该模块的 API 宏；类上的宏同时决定 typeinfo 与
  vtable 的可见性，因此跨镜像 `dynamic_cast` 的类必须标注。
- 只在本模块内使用的声明**不要**标注：默认隐藏的价值就是逼出“这到底是不是公开面”的判断。
- 稳定类型键（`ya::type_index_v`）仍然是键的规则：导出修好的是“能不能跨镜像用”，不是“该不该拿 RTTI 当键”。
- 模板与内联：`-fvisibility-inlines-hidden` 负责内联成员，显式实例化需要单独标注。

## 未决

- 期望导出集合怎么来：从标注生成（需要解析器）还是维护 allowlist（改动时要人更新）。先做 allowlist + 差集报告，
  等标注补齐后再尝试生成。
- Windows 侧没有构建机，`dllimport` 路径只能靠推理与静态检查，需要一次真实 Windows 构建才能算验过。
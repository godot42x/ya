# 符号导出契约 当前状态

更新：2026-11-29

## 现在

E1（core）已完成并验绿：

- POSIX 的 `YA_API_EXPORT` 落成 `__attribute__((visibility("default")))`（未定义时为空）。
- `ya-foundation-core` 自身的 TU 用 `-fvisibility=hidden -fvisibility-inlines-hidden` 编译（放在编译标志轴上，不用 `set_symbols`，因为 xmake 的 symbols 轴与 `-g` 共用，置 hidden 会同时丢掉调试信息）。
- 按链接错误补齐了 core 的导出标注。

## 结果（core 释放构建导出表）

- 742 →（只翻隐藏、未补标注）530 →（补齐标注）569；消费侧仍需要的符号 0 缺失。
- 补齐的 6 组标注全部是链接器点名、此前靠"导出全部"侥幸连上的：`FPath`/`FPathParseResult`/`FPaths`、`VirtualFileSystem`、`ScriptError`、`Meta::ManipulateSpec`、`MallocAllocator`、`CountingAllocator<Backend>`。类级标注同时收回了 typeinfo/vtable（`_ZTI`/`_ZTV`）导出，跨镜像 RTTI 才成立。
- 依赖链未动：core 仍是 shared（`libya-foundation-core.dylib`），消费边界不变。

## 已验

- core 构建通过；`./ya test --target ya` 2206 passed / 4 skipped / 0 failed。
- 真实编辑器（HelloMaterial，`--editor`）渲染 2342 帧后自退，exit 0。

## 为什么停在 E1（调度缺陷，已修）

E2 原计划排在 GL 移植之后（避免同改 RHI 公开头）。GL 线 `recover/49`–`recover/52` 已全部落 main，这个约束已过期，但当时没有写下“激活条件”，于是它在没有阻塞的情况下停了三轮。教训：延期项必须带一个可判定的解阻条件，并挂在计划里，否则它只会静默消失。

## E2 解阻后的机制调整

- 隐藏可见性标志从 `Engine/Source/Framework/Core/xmake.lua` 收进 `ya_std_module()`（`Engine/Source/Source.xmake.lua`）：所有 shared 模块共用一处；monolith（static）与 Windows 不加（Windows 走 `dllexport` 宏轴）。E1 的按目标写法是“先证明契约成立”的最小步，不该扩散成逐个目标复制。
- 逐模块推进期间用一份显式的“尚未标注模块”名单保持每次提交全绿：已标注模块翻隐藏，未标注模块暂不加标志；名单清空后删除，再上 E4 门禁。名单本身是过渡物，不允许长期存在。

## 下一步

E2（rhi）→ E3（其余模块）→ E4（导出表门禁），机制收进 `ya_std_module()` 后按“翻隐藏 → 按链接错误补标注 → 导出表对账”推进。

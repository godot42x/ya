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

## 下一步

E2（rhi）/ E3（其余模块）按序推进，各自只改本模块与其 xmake，先翻隐藏再按链接错误补标注。E4 做产物导出表门禁（实际 vs 期望，先 allowlist 再收紧）。

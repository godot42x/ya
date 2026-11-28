# release-image-contract 当前状态

更新：2026-11-29

## 现在做到哪

- 机制已钉死（见 plan.md 的证据段）：release 模式下 binary 带 `symbols=hidden`，dylib 导出。
- 规模已摸清：
  - 公开头里可变的 `inline static` 数据成员约 9 处：`Core/Memory/Allocator.h` 的 6 个计数数组、
    `Core/Profiling/StaticInitProfiler.h` 的 2 个标记、`Core/Base.h` 的 `defaultAllocator`。
  - 会被跨镜像 `catch` 的异常类型 2 处：`Core/Scripting/ScriptValue.h` 的 `ScriptError`、
    `ScriptApiRegistry.h` 的 `ScriptApiRegistry::Error`。
- release 全量 40 红中能归到这两类的约 13 条（分配器 3、脚本/反射 10）；主题簇 27 条尚未证明同源，单独排查。

## 下一步

1. 分配器计数：6 个按 owner 键的模板数组收成一个非模板的 out-of-line 状态（模板只转发）。
2. 异常类型：给 `ScriptError` / `ScriptApiRegistry::Error` 一个 out-of-line key function。
3. 检查器：`0_include` 禁止可变 `inline static`；异常类型必须可跨镜像 catch；两条都要能红。
4. 主题簇 27 条单独定性（同一个 hidden 机制，还是 NDEBUG/资源差异）。

## 未决/风险

- 给 binary 改成 `symbols=public` 是更省事的路，但它依赖链接期合并、保留全部符号，且解决不了 RTTI 那条；不采用。
- `StaticInitProfiler` 的 2 个标记可能是有意每 TU 一份（用于度量静态初始化），改动前先确认语义。
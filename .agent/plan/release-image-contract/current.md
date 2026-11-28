# release-image-contract 当前状态

更新：2026-11-29

## 现在做到哪

- 机制钉死，并且量到了边界：坏的是 **dylib default + binary hidden** 这种混合可见性；
  debug 的 default/default 靠 typeinfo 名字符号链接期合并才“看起来正常”。证据在 plan.md。
- release 全量从 40 红降到 25 红，转绿的 15 条全部由这两类机制解释，没有新增红：
  - 分配器计数 3（`Core/Memory/Allocator.h` 的 6 个模板数组收成 `detail::FAllocatorCounters`
    一份 out-of-line 状态，模板只转发）；
  - `ScriptError` 跨镜像 catch 9 与 `std::any` 元数据 3（`ScriptError`、
    `ScriptApiRegistry::Error`、`Meta::ManipulateSpec` 各给一个 out-of-line key function）。
- `Core/Base.h` 的 `defaultAllocator` 一并 out-of-line（当前无消费者，预防性）。
- `StaticInitProfiler` 的两个标记：确认按 TU 一份是语义要求（`recordStart` 的
  `compare_exchange` 只接受第一个调用者），加 `image-state-waiver` 说明，不动代码；
  而且那一支只有非 GCC/Clang/MSVC 才参与构建，不是任何红的成因。
- 检查器 `Script/ya_tools/checks/check_image_state.py` 接入 `./ya lint`（两行：
  `image-state`、`image-state-selftest`）。旧 `ya_agent_static_lint.py` 漏判的形状也已查明：
  `inline` 在前 + 花括号初始化的成员声明被当成“定义在 .cpp 的声明”，Allocator.h 那 6 个
  数组正是这个形状，所以那条规则此前从未生效。
- 剩下的 25 条已定性，是同一族的另一条路径：`GUI/Widgets/Style.h` 的 `UIStyleSet` 用
  `std::type_index(typeid(TStyle))` 做桶键，混合可见性下类型身份失效，测试镜像 define 的
  样式在 GUI 侧 find 不到、回落到默认主题。稳定键在仓库里已有：`refl::type_index_v<T>`
  （编译期对 compilerTypeName 做 FNV），`diagnoseStyleKey` 已经在用。

## 下一步

1. 主题簇换键（`std::type_index` → `ya::type_index_v`），25 条一起验收；这条车道只定性不改。
2. `0_include` 之外的镜像边界（插件、示例工程）还没有检查器覆盖，需要时再加 `--paths`。
3. 检查器只判“静态可知”的用法：`std::any` 里的非异常 payload 没有静态判据，
   `ManipulateSpec` 这处是人手改的。

## 未决/风险

- binary 改 `symbols=public` 依旧不采用（理由见 plan.md）：它解决不了类型身份那条。
- 给 `Meta::ManipulateSpec` 加 key function 的代价是多一个 vptr（8 字节）且不再是指定初始化
  的聚合类型；替代方案（在编辑器侧比较 type_info 名字再 reinterpret）是拿 UB 换 8 字节，不取。

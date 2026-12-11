---
title: release 下 theme 家族查找全部落空：std::type_index 不是跨镜像身份
triggers: release 下 theme 家族查找全部落空（控件拿默认样式）——`UIStyleSet` 按 `std::type_index` 分桶，而 RTTI 跨 dylib 不唯一（arm64 Apple 的 unique 与非 unique 副本永不相等）：同一类型名两个地址、`hash_code()` 一个是指针一个是字符串，只有 `ya::type_index_v` 两边一致；含探针配方与「跨镜像键禁用 typeid」规则
domain: gui
---

# release 下 theme 家族查找全部落空：std::type_index 不是跨镜像身份

## 症状

release 构建的 UI **完全没有主题**：每个控件 `resolveThemeStyle` 都拿不到主题里的样式，
退回默认构造的 `TStyle`。`ToolControlsTest.SelectableRowHoverUsesThemeFill` 在 release 下红，
实际颜色是默认 hover 灰（0.24/0.26/0.31），期望是主题定义的 (1.0, 0.2, 0.1)。
同一份源码 `./ya cfg --mode debug` 后 777 全绿 —— 所以不是主题内容/控件路径的问题，是**查找键**的问题。

## 证据（`UIStyleSet::define` / `find` 里临时打印，release 构建）

```
release  define: type=N2ya19FSelectableRowStyleE typeinfo=0x1030965b0 stdhash=4303835074          reflid=9901910648621586966
release  find  : type=N2ya19FSelectableRowStyleE typeinfo=0x1037e55a8 stdhash=2038663681165969205 reflid=9901910648621586966
debug    define: type=N2ya19FSelectableRowStyleE typeinfo=0x1036d8d18 stdhash=2038663681165969205 reflid=9901910648621586966
debug    find  : type=N2ya19FSelectableRowStyleE typeinfo=0x10617a9c8 stdhash=2038663681165969205 reflid=9901910648621586966
```

- 同一个类型名，**两个 type_info 对象**（地址不同）——release 和 debug 都如此。
- release：`std::type_index` 的 `hash_code()` 两边不同，一个是 djb2 字符串哈希（4303835074），
  一个是名字指针（2038663681165969205）→ 说明两侧的 RTTI 副本**不是同一类副本**。
- debug：`hash_code()` 两边相同（都是指针哈希，且名字指针被解析到同一处）→ 碰巧仍然相等。
- `refl::type_index_v`（编译期 FNV 类型名哈希）**四种组合都相同**。

## 根因

`UIStyleSet` 原来按 `std::type_index(typeid(TStyle))` 分桶，于是「主题由 A 镜像定义、控件在 B 镜像里查找」
这条路径依赖 RTTI 跨镜像唯一。arm64 Apple 的 libc++ 用的是 `_LIBCPP_TYPEINFO_COMPARISON_IMPLEMENTATION == 3`
（NonUniqueARMRTTIBit）：每个 type_info 副本带「唯一/非唯一」位；**一个 unique 副本和一个 non-unique 副本永远不相等**，
hash 也分别是指针与字符串。release 的 `-O3` 把 `define<TStyle>` / `find<TStyle>` 内联进各自镜像，
两侧各自命名自己的 RTTI 副本，正好落成「一份 unique + 一份 non-unique」→ 查找必然 miss；
debug 下两份副本的名字指针被解析到同一处（实测 hash_code 相同），所以碰巧仍然相等、看起来是绿的。

这也是为什么「pristine HEAD 在 release 下红、debug 下绿」——与主题内容、控件 fallback、导出宏都无关。

## 修法

桶键从 `std::type_index(typeid(TStyle))` 换成 `ya::type_index_v<TStyle>`（`Core/TypeIndex.h`，
reflects 的编译期类型名哈希，跨镜像一致）。同一个类里 `diagnoseStyleKey(name, ya::type_index_v<TStyle>)`
本来就在用稳定 id —— 一处两套身份，只有一套是对的。

## 规则（会再犯，所以记住）

**跨镜像（一个模块定义、另一个模块查找）的键里禁止出现 `typeid` / `std::type_index` / `typeid(T).hash_code()`。**
一律用 `ya::type_index_v<T>`。判断"会不会跨镜像"不能只看本地调用点：GUID/主题表/注册表这类东西，
定义方永远可能在另一个 dylib 里。

同类未收口（本次未动，scope 之外）：
- `Core/MessageBus.h` 用 `typeid(T).hash_code()` 当订阅键 —— 跨模块订阅是同一个坑，
  而且它在 `YA_ENSURE` 里还对 key 做相等比较。
- `Core/Common/RetainedResource.h` 用 `std::type_index` 做类型检查（同镜像内比较，风险低但值得审计）。

## 复现 / 验证

```
./ya cfg --mode release && Script/agent/ya_build.py ya-gui-closure-test
./build/macosx/arm64/release/ya-gui-closure-test --gtest_filter=ToolControlsTest.SelectableRowHoverUsesThemeFill
# 修复前：1 FAILED（默认 hover 灰）；修复后全绿（777/777）
```

探针配方：在 `UIStyleSet::define` / `find` 里临时 `YA_CORE_INFO` 打印
`typeid(T).name()`、`(const void*)&typeid(T)`、`std::type_index(typeid(T)).hash_code()`、
`ya::type_index_v<T>`；两边打印出来的前三个对不上、第四个对得上，就是这个坑的签名。

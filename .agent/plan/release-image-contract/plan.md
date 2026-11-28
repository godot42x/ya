# release 构建的跨镜像状态契约

## 目标

release 配置下，引擎的可执行文件与共享库对“同一份头文件里的全局状态”必须只有一份。
现在不是：xmake 的 `mode.release` 给所有**非 shared** 目标设 `symbols=hidden`，于是同名的
`inline static` 在二进制里是私有副本、在 dylib 里是导出符号，两者静默分裂。

## 证据（2026-11-29 实测）

- `~/.local/share/xmake/rules/mode/xmake.lua:48-51`：`if not target:get("symbols") and target:kind() ~= "shared" then target:set("symbols","hidden")`；本项目没有覆盖它。
- 同一 TU：真实 release 对象里 `s_totalAllocCount` 是 `weak private external`；同一份源码用
  `xmake show -t` 打印的 flag 串（不含 visibility）重编译是 `weak external`；再加
  `-fvisibility=hidden` 又变回 private——说明真实构建比打印的 flag 多这一项。
- 全量测试：debug 2185/2185 全绿；release 同一提交 40 红，清空测试对象重建后**逐名相同**，不是陈旧对象。
- 坏的条件是**混合可见性**，不是“可见性低”：最小复现（dylib 里 throw、exe 里 catch）里
  keyless 类的 catch 在 default/default 命中、**default(dylib) + hidden(exe) 不命中**；
  hidden/hidden 时 keyless 反而命中，但有 key function 的类型会因为 dylib 不导出 typeinfo
  而链接失败——三种组合各有各的坏法。混合组合下 `type_info::operator==`、
  `std::type_index` 相等、`hash_code` 一起失效。debug 是 default/default，
  靠 typeinfo 名字符号在链接期合并成一份才“看起来正常”——所以 debug 全绿不能证明这条不存在。

## 两条不同性质的缺陷

| 类别 | 机制 | 修法方向 |
| --- | --- | --- |
| 跨镜像 inline static | 二进制 hidden 而 dylib 导出，两处状态各走各的 | 这类状态只能有一个 out-of-line 定义（在所属模块的 dylib 里）；模板参数若不参与键，就不该按模板各存一份 |
| 跨镜像类型身份 | 无 out-of-line key function 的类，clang/Darwin 默认发射 private typeinfo（`-fvisibility=default` 也改不动），混合可见性下 `catch` / `std::any_cast` / `std::type_index` 三条路径一起失效 | 类型身份要有单一权威：out-of-line 虚函数/析构当 key function。显式 visibility 实测无效，不是替代方案 |

## 不变量

- `0_include` 公开头里不出现可变的 `inline static` 数据成员（公开头会被别的镜像消费，等于把“每镜像一份”写进接口）。
- 引擎抛出的异常类型在被其它镜像 `catch` 的前提下，typeinfo 必须唯一。
- 检查器必须能对这两条判红，并做控制项敏感性（故意造一个违规必须红）。

## 验收

- release 全量测试中由这两类机制解释的红转绿；debug 保持 2185 全绿。
- `nm` 证据：release 产物里不再有被跨镜像引用的 `weak private external` 数据符号。
- 检查器双向自检通过，并接入 `./ya lint`。

## 为什么 `std::type_index` 在这里失效（ABI 规则，不是标准库缺陷）

arm64 Apple 的 libc++ 走 `NonUniqueARMRTTIBit`（`_LIBCPP_TYPEINFO_COMPARISON_IMPLEMENTATION = 3`），
其头文件把规则写明了：RTTI 指针的最高位标记“这份 typeinfo 不保证程序内唯一”；比较时
**两份都唯一才比地址，两份都不唯一才比类型名字符串，一份唯一一份不唯一则必然不等**。
“跨链接镜像边界时，这类类型被视为不同类型”是设计意图，不是 bug（`typeinfo` 头 142–172 行）。

我们的构建恰好制造了混合态：`mode.release` 让 binary 侧走 hidden（非唯一位），dylib 侧保持默认可见
（唯一）。于是同一类型在两边的 `operator==`、`std::type_index`、`hash_code()` 全部不等——这正是
实测到的 `operator_eq=0 type_index_eq=0 hash_eq=0`。debug 是统一的 default/default，所以全绿；
**不能用 debug 绿来否定这条**。

## 可复用的既有解法

仓库里早有正确键：`refl::type_index_t` 在 2026-07-22 的 `[reflection] stabilize type identity across
modules` 里，从“运行时自增 uint32”（每个镜像各一份计数器，跨模块必不同）改成**编译期对
`compilerTypeName<T>()` 做 FNV-1a 的 uint64**，并配 `canonical_type_name` 去掉 struct/class/enum
前缀，保证 MSVC 与 Clang 得到同一个键。今天它经 `Core/TypeIndex.h` 暴露为 `ya::type_index_v<T>`。

所以问题不是缺解法，而是**解法没覆盖到位**：同一个身份存在两套键。

| 位置 | 现在的键 | 后果 |
| --- | --- | --- |
| `GUI/Widgets/Style.h` 的 `UIStyleSet` 桶键 | `std::type_index(typeid(TStyle))`，而同文件 `diagnoseStyleKey`/`lookupStyleKey` 已用 `ya::type_index_v` | 样式找不到，回落默认主题（release 25 条） |
| `Core/MessageBus.h` 的订阅类型键 | `typeid(T).hash_code()` + `YA_ENSURE(subscriber.type == type)` | 跨镜像订阅者**静默收不到消息**（6 个使用点，无测试） |
| `Core/Common/RetainedResource.h` | `std::type_index` 运行时类型检查 | 需按“是否跨镜像”分类，跨则同样失效（RHI 3 处 + 编辑器 1 处） |

## 检查器范围（克制）

不新增第三条检查器：规则并进 `check_image_state.py`（它的主题就是跨镜像状态），只加一条
`[identity-key]`——`0_include` 内禁止把 `std::type_index`、`typeid(T).hash_code()` 当身份键；
`typeid(...).name()` 仅作显示不算；推荐且唯一允许的键是 `ya::type_index_v`。

首次全量扫一遍当训练集（当前命中 10 处：Style 2、MessageBus 5、RetainedResource 3），逐处修或写
可被否定的豁免理由；接入 commit hook 后只扫改动文件（`--changed`），`./ya lint` 保留全量。
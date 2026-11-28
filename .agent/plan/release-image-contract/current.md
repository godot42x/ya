# release-image-contract 当前状态

更新：2026-11-29

## 现在做到哪

- 机制钉死，并且量到了边界：坏的是 **dylib default + binary hidden** 这种混合可见性。arm64
  libc++ 用 typeinfo 指针最高位标记“这份 typeinfo 是否保证程序内唯一”（`NonUniqueARMRTTIBit`），
  一份唯一一份不唯一时必然不等，于是 `operator==`、`std::type_index` 相等、`hash_code()` 与
  跨镜像 `dynamic_cast` 全部失效；debug 是 default/default，靠 typeinfo 名字符号在链接期合并
  才“看起来正常”。证据在 plan.md。
- release 全量 40 → 25 → 0：2196 跑、2192 过、4 条窗口/GL 既有跳过、exit 0。debug 基线
  （main）2195 过 + 1 skip 不动。
- 三类消费者都已收口，手段只有两种：**编译期稳定键**（`ya::type_index_v<T>`）与**单一 typeinfo**
  （给需要跨镜像辨认的类一个 out-of-line 虚函数，即 key function）。

## 身份键清单（`0_include` 内，全仓扫）

| 位置 | 原用法 | 处置 |
| --- | --- | --- |
| `GUI/Widgets/Style.h` `UIStyleSet::define/find` | `std::type_index(typeid(TStyle))` 桶键 | 换 `ya::type_index_v<TStyle>` |
| `Core/MessageBus.h` 4 个 `subscribe` + `publish` | `typeid(T).hash_code()` 订阅键与 `YA_ENSURE` 判据 | 换 `ya::type_index_v<T>`，`Subscriber::type` 改 `type_index_t` |
| `Core/Common/RetainedResource.h` 字段/构造/`as<T>()` | `std::type_index` 标签 | 留豁免：`as<T>()` 无调用方，只在单镜像内比较；出现跨镜像调用方即失效 |

不算身份、不判：`Core/Scripting/ScriptBindingsDetail.h` 的 `typeid(...).name()` 只是绑定元数据里
的名字串（mangled 名跨镜像相同，且从不参与比较）；`std::any` 没有被当键用（`Metadata::metas`
的键是 `std::string`）。

## 检查器

`Script/ya_tools/checks/check_image_state.py` 三条规则都挂在 `./ya lint`：

- `inline-static`：每镜像一份的可变 static；
- `exception-typeinfo`：异常类型必须有 key function；
- `identity-key`：`0_include` 内禁止 `std::type_index`、`typeid(...).hash_code()`、
  `typeid(...) ==/!=` 作身份键；`typeid(...).name()` 只作显示，不判。

`--changed [--base REV]` 只判 `git diff --name-only <base> -- '*.h'` 命中的公开头，留给提交钩子；
与全量路径共用同一套规则函数。自检 15 例。

## 下一步

1. 导出类缺 key function 尚无规则：能静态判的是“导出类没有任何 out-of-line 虚函数，因此
   `nm` 里没有它的 `ZTI...`”。本轮只把被 8 条用例踩到的两个 Dock 页签控件补齐，其余导出类未普查。
2. `MessageBus` 的跨镜像投递仍无测试：键一致已验证，投递路径未验。
3. `0_include` 之外的镜像边界（插件、示例工程）没有检查器覆盖，需要时加 `--paths`。
4. `std::any` 里的非异常 payload 没有静态判据，`ManipulateSpec` 这处是人手改的。

## 未决/风险

- binary 改 `symbols=public` 依旧不采用（理由见 plan.md）：它解决不了类型身份那条。
- `RetainedResource` 的豁免依赖“`as<T>()` 无调用方”，将来加调用方的人未必看得见这条判据；
  检查器只在该文件被改动时才有机会说话。

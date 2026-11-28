# release-image-contract 当前状态

更新：2026-11-29

## 结果

release 全量 **0 红**（改前 40）：2196 ran / 2192 passed / 4 skipped / exit 0。debug 2196 / 2195 过 / 1 条 GL 绊线跳过。

## 已收口的三类状态

- 分配器计数：6 个按 owner 键的模板数组合成一个非模板的 out-of-line 状态（`detail::FAllocatorCounters`）。
- 异常/元数据类型：`ScriptError`、`ScriptApiRegistry::Error`、`Meta::ManipulateSpec` 补 out-of-line key function。
- 身份键：`Style` 桶键与 `MessageBus` 订阅键改用已有的 `ya::type_index_v<T>`；Dock 页签控件补 out-of-line 析构，
  修跨镜像 `dynamic_cast` 拿 nullptr（同一 ABI 规则的第三种消费者）。

## 检查器

`check_image_state.py`：`0_include` 内可变 `inline static`、派生 `std::exception` 缺 key function、
`std::type_index`/`typeid(...).hash_code()` 作身份键三条规则；`--changed [--base REV]` 只判改动头，
与全量共用同一个 `scan_headers()`。全量首次扫出 10 处代码点，已全部处置或写可被否定的豁免。

## 未决

- `MessageBus` 跨镜像投递仍无测试（只证明了键不随镜像变）；补一个 dylib 发/可执行收的用例才算验过。
- 其余导出类缺 key function 没有普查。静态 lint 只能近似（公开头里的多态类会大量误报），
  倾向做成产物级检查：`nm` 里被 `dynamic_cast` 命中的类必须在某个 dylib 导出 `ZTI`，
  `needs=("release-build",)`，缺产物时 skip 而不是红。
- `RetainedResource` 的 `std::type_index` 保留，豁免依据是 `as<T>()` 全仓 0 调用方；
  一旦出现跨镜像消费者必须改建 `ya::type_index_t`，否则静默返回 nullptr。
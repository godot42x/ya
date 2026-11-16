---
name: ya-cpp-style
description: YA Engine C++ 命名、排版、所有权、借用与热路径实现建议。
---

## 适用范围

新增或修改 C++ 时使用。这里区分项目风格与工程取舍；架构规则以 [architect](../../architect/README.md) 已批准条款为准，通用审查流程见 [code-review](../code-review/SKILL.md)。

## 项目风格

- 类型用 `PascalCase`；枚举沿用所在模块的 `E<Name>::T` 或 `enum class E<Name>`。
- 私有成员用 `_camelCase`，公有成员、局部变量和函数用 `camelCase`，常量用 `UPPER_SNAKE_CASE`；接口前缀用 `I`，数据类型可用 `F`。
- 成员变量声明在方法之前，便于先理解类持有的数据。
- 类型别名使用 `using`，不新增 `typedef`；别名由所属头声明，其他位置引用。
- 排版以仓库 `.clang-format` 为准，保持所在文件一致。复杂分支可加作用域；不另立与 formatter 冲突的 case 大括号或屏幕宽度规则。
- 只读局部优先 `const`，但不为 const 阻碍必要移动。注释解释约束和原因，不复述语句。

## 先选所有权，再选类型

| 语义 | 常用表达 | 需要说明 |
| --- | --- | --- |
| 独占并转移 | 值或 `std::unique_ptr<T>` | 接收者何时取得所有权 |
| 真实共享生命周期 | `std::shared_ptr<T>` | 哪些 owner 必须共同持有，如何终止循环 |
| 非空借用 | `T&` / `const T&` | owner 与有效期 |
| 可空借用 | `T*` / `const T*` | 空值语义、owner 与有效期 |
| 新结果或独立快照 | 值返回 | 复制、移动或快照成本 |

- 不因“生命周期不清楚”默认使用 shared_ptr；先查明 owner。`stdptr<T>` 是 shared_ptr 别名，具有共享所有权和计数成本。
- 构造沿用 `makeShared<T>` / `makeUnique<T>`。直接资源管理应封装在清晰的 RAII owner 中。
- 跨 DLL 的单例、注册表和 context 必须核查实际链接与唯一 owner；仅把函数移到 `.cpp` 不足以保证全进程唯一。见 [cross-platform](../cross-platform/SKILL.md)。

## 参数、返回值与失效

- 基础类型、指针及复制便宜的小型值类型可按值传入；较大只读对象通常用 `const T&`，连续区间可用 span/string_view 等借用视图。
- 消费或保存输入时，根据语义选择值、移动或 owning 参数，避免为了统一 const 引用而在内部再复制。
- 返回成员或缓存引用前明确：owner 是否仍存活、修改/清理/rehash 是否使引用失效、消费者是否跨线程或异步持有。
- 需要跨失效边界的调用方返回值快照或持有明确 owner。不能仅凭“命中缓存”决定返回引用。
- 借用视图不延长底层对象生命期；不要返回局部对象、临时字符串或失效容器元素的引用。

## 回调

- 无捕获回调、C ABI、反射 operation table 可以使用函数指针，优先用有语义的 `using` 命名签名。
- 需要保存带捕获的可调用对象时可用 `std::function`；确认捕获对象有效期、复制与分配成本。
- 立即调用且无需存储时可用模板 callable 或现有借用包装；策略需要对象身份和稳定接口时再考虑虚接口。
- 异步回调写清取消、卸载、重入和线程规则。热路径避免每次重新构造 owning wrapper。

## 结构与性能

- 状态机和 resolve 流程可以保持清晰的 switch；是否拆函数看职责、错误路径和理解成本，不按行数或嵌套层数机械决定。
- 公共逻辑属于同一稳定职责时可提取；一次使用也可能有独立边界，多次使用也不必强行统一。
- 简短访问器可写头文件。内联选择还涉及依赖、ABI、编译成本和优化器，不把头内定义等同于性能收益；热路径结论用测量支撑。
- 每帧路径关注堆分配、较大对象复制、重复查询与排序。优先消除实际成本，例如重复 map 查询或 substr 临时字符串；保留清晰的生命周期。

## 渲染与生成物

GPU 句柄、view、descriptor 和录制参数可能是借用。沿实际消费链核查 CPU 参数复制时机、record/submit 消费与 GPU 完成边界，不能把这些边界混为函数返回。
具体资源保活检查见 [render-arch](../render-arch/SKILL.md) 及其 [生命周期参考](../render-arch/references/resource-lifetime.md)；资源 resolve 见 [resource-system](../resource-system/SKILL.md)。

生成文件不直接改；shader-facing 布局回到 Slang 生成链。文件与目录重组见 [code-reorganize](../code-reorganize/SKILL.md)。

## 完成核对

- 风格与 formatter 一致；所有权、空值和失效契约能解释清楚。
- 验证覆盖实际风险；没有混入无关重构或未经测量的性能声称。

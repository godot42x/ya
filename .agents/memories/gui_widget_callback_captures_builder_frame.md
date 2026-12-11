---
title: widget 回调捕获构建函数的栈帧
triggers: builder 把 `FSettingsCallbacks` 留在栈上、`changed` 用 `[&callbacks]` 捕获形参引用 → 点击时读已销毁栈帧里的 `std::function`，`__value_func::operator()` 跳 0xa5a5…；callbacks 必须按值收并由 handler 持有；含「为什么 headless 自测一直是绿的」与深栈+涂抹栈的确定性复现配方
domain: gui
---

# widget 回调捕获构建函数的栈帧

## 症状

托盘产品 TrayMonitor 的设置页里，点任意一行服务的开关（用户报的是关掉 yunyi）→ 立刻 SIGSEGV，
栈顶是 `std::__1::__function::__value_func<void ()>::operator()`（`function.h:274`），
往下才是 `buildSettingsUI::$11`（`callbacks.onChanged()` 那一行）、`$1`（switch 的 `_onChanged`）、
`UISwitch::setChecked`。**崩溃帧里的 lambda 目标没有符号**——被调用的那个 `std::function` 本身
已经不在活内存里了；这是「读已销毁对象」而不是「回调实现有 bug」的签名。

## 根因

`FContent::buildTrayUI` 把 `FSettingsCallbacks` 建成栈上局部对象，传给
`buildSettingsUI(..., const FSettingsCallbacks& callbacks)`；builder 里的 `changed` 用
`[rememberScroll, &callbacks]` 捕获了这个**形参引用**，再被按值复制进 8 处控件 handler
（每行 switch 的 `_onChanged`、row/add 的 `onSelect`、combo、添加/删除/保存/重新载入按钮）。
这些 handler 在 `buildTrayUI` 返回之后才被点击触发，于是从一块已经还给调用方的栈内存里读
`std::function`（`__f_` 成了垃圾指针），`__value_func::operator()` 一跳就飞。
页面只在构建期借用调用方栈帧，handler 的寿命却跟树一样长——这就是缺口。

只有「返回」按钮安全：它是 `[callbacks]` 按值捕获的。**在每个按钮里各自 copy 一次 callbacks
修不掉**：同一份捕获里还带着 `changed`，`&callbacks` 就藏在它内部；必须修在 `changed` 或
builder 的形参上。

## 修法（形状，不是补丁）

- builder 的 callbacks **按值收**，页面自己 `make_shared<const FSettingsCallbacks>` 持有，
  handler 只捕获这份共享所有权 → 调用方可以直接传临时对象/栈局部，寿命不再由调用方负责。
- 契约写进函数声明：`state` / `config` 是「编辑中的长寿对象」，callbacks 是「被页面消费的副本」。

## 为什么自测一直是绿的

`GUIHeadlessHost` 只在 `init()` 里 `buildUI` 一次，之后点击都从很浅的栈帧发起：死帧那段内存
没被复用，旧 `std::function` 的字节还在，调用「成功」。产品里 popup 从渲染/tick 栈建，点击走
更浅的事件栈，中间有别的调用写回那段栈 → 崩。
所以复现要同时满足两件事：1) 从**深栈**（~400KB）建树；2) 点击前用 1MB 的 `0xA5` 涂抹那段栈。
只涂抹不加深栈、或只加深栈不涂抹，实测都不稳定（同版本一次绿一次崩）。
涂抹后 `EXC_BAD_ACCESS address=0xa5a5a5a5a5a5a5a5` 就是这条回归的指纹。

## 同类形状（本仓仍存在，未修）

- `rememberScroll` 的 `[liveViewport]` 裸指针随 `changed` 被复制进与 viewport 同级的按钮栏，
  现在只靠「同挂一个 panel、重建前就调用」侥幸安全。
- builder 里指向容器元素的裸指针（如 `FRowPlan::config` 指向 `config.providers` 元素）一旦落进
  handler，就是同级 P0。
- GameEditor `Menu::FItem::fromAction` 把 `ActionMap&` 冻进菜单项。**更正**：`ActionMap` 由
  `EditorRootSession` 以 `shared_ptr` 持有，切 scene 只重绑 document，不重建 ActionMap，所以"随 scene 重建而悬垂"
  这个说法不成立；真实缺口是**额外窗 reclaim** 先销毁 `EditorWindowSession`（连带 4 个 ActionMap）、它 fork 的 tab
  晚一步才随 GUI 树销毁。已改成 `weak_ptr<ActionMap>` 句柄（`makeEditorActionItem`），execute 在调用期 lock。
- 框架侧不兜底：`_onChanged` / `_onSelect` 是裸 `std::function`，直接读成员调用（不像
  `MulticastDelegate::broadcast` 先 snapshot）；`dispatchEvent` 没有「派发期间禁止整树重建」的
  重入保护，靠 host 把重建推迟到下一帧。

## 同族第二例：异步续延按引用吃掉循环体局部

`tmon::fetchAll` 的续延是 `[&http, &provider, ...]`，而 `provider` 是 `refreshAll` 循环里的局部拷贝。
一跳与下一跳之间隔着主队列（响应回来才继续），那时循环体早已走完 —— newapi 配系统令牌是 4 条 path，
第 2 跳起 `makeRequest` 读的就是已销毁的 provider（ASan: stack-use-after-return，read 在 makeRequest）。
规则：**异步续延里出现的每个对象都必须由这一跳拥有**；形参按值 + 续延按值捕获，不要把上一层的引用传下去。

同一次修里还有两条"看起来能跑"的时序：

- `done()` 只看计数器会在安装期归零（invalid URL 是同步回调）→ 循环内触发一次、循环后再触发一次，
  调用方的 "一次只跑一个 refresh" 守卫提前放开，下一轮 `out.assign` 释放在飞续延手里的 `&out[i]`。
  判据要三条同时成立：安装阶段结束 && pending==0 && 未触发过。
- per-type mapping 里的 `json.value()/get<>` 在上游字段变 null 时抛异常，而 completion 跑在主队列上，
  没人接 = `std::terminate`，且 `finish()` 不跑会让 refresh 永久不完成。边界只需要一处 try/catch，
  之后的 `finish()` 必须无条件执行（否则 pending 永远不清零）。

## 框架侧收口（控件自己调 handler）

builder 的生命周期契约只解决了"调用方"。控件**自己**调 handler 也有同一类洞：`_onChanged(...)` 直接读成员，
handler 里重设 `_onChanged` 就会把正在执行的闭包析构掉；`_text` / `_itemId` / presenter 行节点按引用传出去，
handler 一改参数就跟着变，回调返回后读 `row.node->*` 可能已经是 presentier 释放掉的节点。
现在统一：**先拷 handler（必要时连载荷/presenter 数据一起拷）再调用，返回后不依赖成员**。
`WidgetTree::dispatchEvent` 另有派发深度守卫（嵌套 dispatch 拒绝 + WARN，`isDispatching()` 供宿主判断），
宿主必须在 route 返回后再重建树，而不是从 handler 里重建。

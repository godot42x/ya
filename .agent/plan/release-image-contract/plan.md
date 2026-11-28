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
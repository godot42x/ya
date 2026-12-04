---
title: 改 add_defines（含 interface）会正确触发重编，不需要 xmake c；此前「不触发」的结论是误读
triggers: 怀疑改了宏注入但 object 没重编；看到 `.o.d` 里还是旧 `-D` 值就断定构建系统没失效；想靠 `xmake c`、删 build 目录或写版本宏来解决「构建成功还是旧二进制」；要验证某次 define 改动是否真的进了编译命令
domain: build-agent
---

# 改 define 会正确失效依赖方，别急着清缓存

## 结论（有实测）

最小工程验证：shared 的 `moda` 依赖方 `modb`，`add_defines("X=1", {interface = true})`。

- 改 `moda` 的私有 define：只有 `moda` 的 TU 重编，`modb` 不动。
- 改 `moda` 的 interface define：只有 `modb` 的 TU 重编，且它的 `.o.d` 里是新值，`moda` 不动。

这是纯 xmake 行为，`build/.build_cache` 就是 xmake 自己的缓存，键里含命令行。

仓库内验证：往 `ya_std_module` 注入一个语义等价的探针 interface define（`YA_PROBE_DEP=1`），跑
`./ya b ya-testing`，**382 个依赖方 TU 在 42 秒内重编**，`.d` 里带探针；撤掉探针再构建，残余 0 个。

## 那次为什么误判

2026-12-04 导出宏那一轮，我看到 281 个 release `.d` 还是旧形态 `-DYA_*_API=YA_API_EXPORT`，就判定
「xmake 不让依赖方失效」，并写进了导出宏那一笔的正文「附带发现」。实际那些 object 属于
`./ya b ya-testing` **构建图之外**的 target（`ya-render-3d-test`、`ya-windowed-test`、
`ya-gui-widgets-test` 等）——那条命令本来就不会建它们。显式构建它们时 105 秒全部换成了新形态。

那段正文已删，这里留下的是它的更正与证据；那一笔的代码
改动本身没问题。

## 判据

- 「命令行里还有没有旧宏」只有在构建**那个 target 之后**才有意义，拿别的命令的产物会得到假 stale。
- 要确认 define 改动生效，只认该 TU 自己的 `.o.d`（它记录的就是本次编译的命令行）。
- 要确认传播，注入语义等价的探针 define，再看依赖方 `.d`，验完撤掉并复建一次。

## 关联

xmake 上游 #7928 / #7929 是**另一个**问题：共享库依赖的导出表变了，消费者没有被重链。两条都还
open，与 define 失效无关，不要混为一谈。
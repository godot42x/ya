---
title: 未锚定的 `.gitignore` 规则会静默吞掉源码文件
triggers: `.gitignore` 的裸前缀目录规则（`build*`）在大小写不敏感文件系统（macOS `core.ignorecase`）上把 `BuildFoo.cpp`、`BuilderBase.h` 一起忽略——文件在盘上、构建能编到、`git status` 却看不见，提交静默漏掉；含 `git check-ignore -v` 探针矩阵与「目录规则要锚定或带尾斜杠」的约定
domain: build-agent
---

# 未锚定的 `.gitignore` 规则会静默吞掉源码文件

适用场景：

- 往 `.gitignore` 加“忽略构建目录”的规则（`build*`、`dist*` 这类裸前缀）
- 新文件在盘上、`ls` 看得到、构建也能编到它，但 `git status` 里就是不出现，提交时漏掉
- macOS / Windows（大小写不敏感文件系统）与 Linux 混用同一个仓库

## 事故（2026-10-25）

`.gitignore` 里一条 `build*`（未锚定、没有尾斜杠）本意是忽略构建产物目录。它同时命中了
`Engine/Test/Source/GuiWidgets/BuilderConstructStateTest.cpp`：文件在盘上，`ya-gui-closure-test`
的目录 glob 照样把它编进去、用例照样在跑，但 `git status` 从不显示它 —— 这份源码**永远不会被提交**。

惩罚是“静默”：构建全绿、测试通过，唯一异常是它不在版本库里。任务收尾核对时才发现，
临时靠改名（`ConstructStateContractTest.cpp`）绕开，随后把规则修掉。同一规则还吞掉了
`BuilderBase.h` 这种公开头文件 —— 只要路径里某个组件以 `build` 开头。

诊断只要一条命令：

```bash
git check-ignore -v <path>   # 打印命中的规则与规则文件行号；无输出 = 未被忽略
```

## 为什么 macOS 更危险

`build*` 是按**路径组件**做通配匹配的，而 git 的匹配是否区分大小写取决于文件系统与
`core.ignorecase`：macOS 默认 `true`，于是 `BuildFoo.cpp` / `BuilderBase.h`（大写 B）同样命中
`build*`。同样的规则在大小写敏感的 Linux 上只吞小写 `build*` 文件，中招概率低得多 ——
所以这个坑通常在 macOS 上先炸，然后被当成“工具/索引坏了”。

## 修法与探针矩阵

`build*` → `/build*/`（锚定到仓库根 + 尾斜杠）。锚定去掉“任意深度”的误伤，尾斜杠让规则
**只能匹配目录**，源码文件（任何 `*.cpp` / `*.h`）从构造上就不可能命中。同时删掉了同样
大小写不敏感的裸名规则 `build`（`/build*/` 已覆盖真实产物；裸名还会命中嵌套的 `Build/` 源码目录）。

判断一条规则“只忽略产物”的方法，是跑一个探针矩阵（`git check-ignore -v` 逐条看）：

| 探针 | 期望 |
| --- | --- |
| `BuildFoo.cpp`、`Engine/**/BuildFoo.cpp` | 未命中（源码） |
| `Engine/Source/Build/Thing.cpp` | 未命中（源码目录） |
| `build/`、`build_cache/`、`build-tmp/`、`build.ccache/` | 命中（产物） |

收紧后全仓扫一遍“谁依赖这条规则”：本仓库的产物只有根目录的 `build/` 与 `build_cache/`，
没有嵌套的 `build*` 目录，所以根锚定规则不漏产物（`git status --ignored` 里仍然是这两条）。

## 规则

- **目录规则要锚定或带尾斜杠**：`/build*/`、`/build_cache/`、`Engine/Saved/`；不要写裸前缀
  `build*` —— 前缀会同时匹配文件和目录，再叠上大小写不敏感就是源码杀手。
- 精确名字规则（`install` / `bin` / `lib`）也是大小写不敏感的，同名**源码目录**照样被忽略；
  这些名字本来就有嵌套第三方树在用（`Engine/ThirdParty/*/bin`），所以保留精确名、不要升级成前缀。
- 新文件“在盘上但 `git status` 没有”时，先 `git check-ignore -v`，不要先怀疑索引损坏或工具缓存；
  修复后把探针矩阵里的源码路径加进自检，别只验证产物仍被忽略。
- 靠人记规则不可靠，现在有自动守卫：`./ya ci --group gates` 跑 `Script/ya_tools/checks/ignored_source_lint.py`，
  被忽略的未跟踪**代码**文件（`.c/.cc/.cpp/.h/.hpp/.mm/.lua/.py/.slang` 等）会带着定规则的
  `.gitignore` 行一起报出来；`.md` 有意不在监控范围（plans/notes 这类文档本来就被有意忽略，
  报出来只会误报）。它的 `WHITELIST` 每条都带理由，
  新增条目同样要写理由（守卫位置与白名单理由也记在 `../skills/ya-build/references/project-init.md`）。

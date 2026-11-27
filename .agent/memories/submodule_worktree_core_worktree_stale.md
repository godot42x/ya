---
title: 子模块 core.worktree 被写成 lane 相对路径 → main 的 git 全挂
triggers: 旧 lane（共享模块仓 + linked worktree）里 `git status` 直接 fatal `cannot chdir to '../../../../../../../../<lane>/...'`；写入者是 git 自己（lane 里 `./ya cfg` 的 `submodule update` 先把它清成 unset，下一次 `worktree add` 按 worktree admin dir 的深度补写 8 个 `..`），`<unset>` 无害、8 个 `..` 致命；新布局每个 checkout 自带模块仓、不会再出现，遇到旧 lane 用 `repair --path` 换成独立模块仓
domain: build-agent
---

# 子模块 core.worktree 被写成 lane 相对路径 → main 的 git 全挂

## 症状

在 main checkout 里 git status 直接失败（任何遍历子模块的命令都一样）：

```
fatal: cannot chdir to '../../../../../../../../ya-wt-content-browser/Engine/Plugins/log.cc': No such file or directory
fatal: 'git status --porcelain=2' failed in submodule Engine/Plugins/log.cc
```

等于挡住所有需要在 main 上做 git 操作的人，而 `ya_worktree.py status` 一直是 `view=ok`。

## 根因（临时仓库端到端复现过，不是推测）

写入者是 **git 自己**，不是 `ya_worktree.py`：

1. 在 lane 里跑 `./ya cfg` → `setup_submodules.py:ensure_small_submodules` → `git submodule update --init`，
   这一步会把共享 config（`.git/modules/<rel>/config`）里的 `core.worktree` **删掉**（unset）。
   此时 checkout 仍然可用（git 从 module dir 推得出 worktree），所以什么都看不出来。
2. 下一次任何 lane 的 `new`/`repair` 在这个子模块仓库里跑 `git worktree add` 时，git **补写**一条
   `worktree = ../../../../../../../../<某个 lane>/Engine/Plugins/<name>`：按 **worktree admin dir**
   （`.git/modules/<rel>/worktrees/<name>/`，比共享 git dir 深三层）算出来的相对路径，写完它自己也
   chdir 不了，于是 `worktree add` 返回 128。
3. 从那以后 main 的每条 git 命令都 fatal。

两个坏形态要分清：**`<unset>` 无害**，**8 个 `..` 的那条才致命**。
所以判「坏没坏」只能跑 `rev-parse --show-toplevel` 探针，不能只比字符串。

## 第二个陷阱：cwd 在坏仓库里时 `git config --file` 也会死

git 启动时先解析「当前目录属于哪个 checkout」，**再**看参数。所以在坏掉的 checkout 里跑
`git config --file <绝对路径> --get core.worktree` 同样 `fatal: cannot chdir`。
修 config 的代码因此不能靠 git 读、也不能拿坏仓库当 cwd 去写：
读＝直接解析 config 文件（`[core]` 段的 `worktree`），写＝`git config --file` 但 cwd 放在仓库之外。
同理 `git --git-dir=<坏 checkout>` 也没用。

## 现状：共享模块仓已废弃，故障不可能再发生

2026-11 起每个 checkout **自带一份模块仓**：lane 的四个子模块由
`git -C <lane> -c submodule.<rel>.url=<主checkout>/<rel> submodule update --init` 本地 clone，
模块仓落在 `<主>/.git/worktrees/<lane>/modules/<rel>`。index、refs、`core.worktree` 都是这个 lane
自己的，主 checkout 只被读。于是：

- 没有人再写共享 config 的 `core.worktree`，上面第 2、3 步的前提消失；
- `git worktree remove --force <lane>` 就够，模块仓随 lane 的 admin 目录一起消失，不需要 `worktree prune`；
- 旧的 `normalize` 子命令与归一化模块已随布局删除（净减约 450 行）；遇到旧 lane 用
  `ya_worktree.py repair --path <lane>` 换成独立模块仓。

保留这条记忆是为了：**再看到 `cannot chdir` 时知道它只可能来自旧 lane**，以及下面那条重构教训。

## 重构教训：薄包装层必须有断言（这次真漏了）

抽共享模块时删掉了单数版 `normalize_submodule_core_worktree()`，而 `remove_submodule_worktree()` 里还留着一处调用。
27 条 selftest 只走 `normalize` / `probe` / `ensure_small_submodules`，**从来没调用过** `remove_submodule_worktrees()`
（`rm` 的第一步）和 `cmd_repair()` —— 结果共享模块被测过了、包装层坏着没人知道，最后是 Lead 删车道时撞上 `NameError`。

现在补的：

- selftest 覆盖三个入口：`materialize_submodules`、`remove_submodule_worktrees`（rm 的步骤）、`cmd_repair`（repair 入口）。
- 另加静态检查 `undefined_global_names()`：AST 扫「Load 了但全文件没有定义/导入」的名字，对
  `ya_worktree.py` / `setup_submodules.py` 各跑一次（`selftest` 里执行）。构造性验证过——
  把单数版调用塞回去，它立刻报 `['normalize_submodule_core_worktree']`。

判据：**重构挪动了名字，就要有一条断言真的调用挪动后的路径**；纯名字层面的保护用静态检查（一次 AST 的成本），
不要指望运行路径自己走到。
## 判据（下次别再踩）

- 报错形如 `cannot chdir to '../../../../../../../../<lane>/...'`：直接看对应
  `.git/modules/<path>/config` 的 `core.worktree`，不要翻 `worktrees/` 条目（那里通常全是好的）。
- 正确形态＝相对**共享 git dir** 的层数：`Engine/Plugins/log.cc` 是 5 个 `..`，
  `Engine/ThirdParty/LearnOpenGL` 也是 5 个（2 + 路径段数）。
- 恢复顺序：`repair --path <lane>`（把旧布局换成独立模块仓）→ main 跑 `git status` 确认。

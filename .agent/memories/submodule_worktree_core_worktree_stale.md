---
title: 子模块 core.worktree 被写成 lane 相对路径 → main 的 git 全挂
triggers: main 里 `git status` 直接 fatal `cannot chdir to '../../../../../../../../<lane>/...'`——写入者是 git 自己（lane 里 `./ya cfg` 的 `submodule update` 先把它清成 unset，下一次 `worktree add` 按 worktree admin dir 的深度补写 8 个 `..`），`<unset>` 无害、8 个 `..` 致命；修法 `ya_worktree.py normalize`（只改 config），坏仓库里连 `git config --file --get` 都会死在同一个 chdir 上（要直接读文件/把 cwd 放仓库外），`selftest` 复现整条链路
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

## 工具侧现状（task-35 + task-36 之后）

规则只有一份，在 `Script/ya_tools/environment/submodule_config.py`：

- `value_for(rel)`：唯一算术（`"../" × (2 + 路径段数) + rel`，`Engine/Plugins/log.cc` 是 5 个 `..`）。
- `read_from_file()`：直接解析 config 的 `[core] worktree`（**不经 git**，见上面的 chdir 陷阱）。
- `normalize(primary, rel)` / `normalize_all()`：幂等；写用 `git config --file`，cwd 放在仓库之外。
- `probe(checkout)`：`rev-parse --show-toplevel` 只读探针。
- `submodule_paths(checkout)`：直接读 `.gitmodules`（同样不依赖坏 checkout 能不能跑 git）。

调用方：

- `Script/ya_tools/environment/setup_submodules.py::ensure_small_submodules` 在 `git submodule update --init` **前后各归一化一次**
  （前：残留坏值会让 update 自己 `cannot chdir`；后：update 就是清空它的那一步）。这是**防患**——
  selftest 里修好之后，下一次 lane 的 `git worktree add` 返回 0，而不是 128。
- `Script/agent/ya_worktree.py`：`new`/`repair`/`rm` 的子模块工作前后各规范一次（`repair` 因此能自愈）；
  `status` 探针 + 单独报「shared checkout 用不了某个子模块」；`normalize` 子命令只改 config、不开 worktree
  （`repair --path <main>` 不要用：主 checkout 自己的子模块不是它的 linked worktree，会被判成拷贝删掉重建）。
- `ya_worktree.py selftest`：临时 primary + 真子模块 + lane worktree，27 条断言复现整条链路
  （含 `ensure_small_submodules` 之后必须是健康形态）。

## 重构教训：薄包装层必须有断言（这次真漏了）

抽共享模块时删掉了单数版 `normalize_submodule_core_worktree()`，而 `remove_submodule_worktree()` 里还留着一处调用。
27 条 selftest 只走 `normalize` / `probe` / `ensure_small_submodules`，**从来没调用过** `remove_submodule_worktrees()`
（`rm` 的第一步）和 `cmd_repair()` —— 结果共享模块被测过了、包装层坏着没人知道，最后是 Lead 删车道时撞上 `NameError`。

现在补的：

- selftest 覆盖三个入口：`materialize_submodules`、`remove_submodule_worktrees`（rm 的步骤）、`cmd_repair`（repair 入口）。
- 另加静态检查 `undefined_global_names()`：AST 扫「Load 了但全文件没有定义/导入」的名字，对
  `ya_worktree.py` / `setup_submodules.py` / `ya_submodule_config.py` 各跑一次。构造性验证过——
  把单数版调用塞回去，它立刻报 `['normalize_submodule_core_worktree']`。

判据：**重构挪动了名字，就要有一条断言真的调用挪动后的路径**；纯名字层面的保护用静态检查（一次 AST 的成本），
不要指望运行路径自己走到。
## 判据（下次别再踩）

- 报错形如 `cannot chdir to '../../../../../../../../<lane>/...'`：直接看对应
  `.git/modules/<path>/config` 的 `core.worktree`，不要翻 `worktrees/` 条目（那里通常全是好的）。
- 正确形态＝相对**共享 git dir** 的层数：`Engine/Plugins/log.cc` 是 5 个 `..`，
  `Engine/ThirdParty/LearnOpenGL` 也是 5 个（2 + 路径段数）。
- 恢复顺序：`normalize` → `repair --path <lane>`（补回 lane 的子模块 worktree）→ main 跑 `git status` 确认。

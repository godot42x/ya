---
name: ya-history-rewrite
description: 在共享分支上重排/合并/丢弃自己的提交，且不伤到并行 agent 的历史。
---

## 适用场景

- 一串提交在同一个问题上来回打转，想合并成一条能读的历史
- 提交信息有过度声称（"fixes X" 但 X 没修好），想改写
- 提交里混入了调试日志、临时改动，想从历史里抹掉而不是追加 revert
- 目标提交下方还压着别人的提交，而动它就必须重写它们

不适用：自己刚做到一半、还没提交的改动（直接改工作区即可）。

## 动手前：先算 blast radius

要重写提交 X，**X 之上的所有提交都会被重写**，不管是不是你的。先回答：

1. `git rev-list --count <X>^..HEAD` 有多少提交会被重写？
2. 其中多少是别的 agent / 别的 session 提交的？（`git log --format='%h %an %s'` 看不出——
   同一个 git 身份会被所有 agent 共用，要看提交内容与主题是否属于自己这条线）
3. 这些提交里有没有人正在改的活？

**判据**：被重写的提交里，别人的如果占多数且主题分散（GUI / editor / 玩法各自成串），
默认**不做**；先把方案和代价说清楚，让对方决定。这条比技术手法重要。

## 唯一安全姿势

**不要**在共享工作区直接 `git rebase -i` / `git commit --amend`。那会把整个工作区
留在冲突中间态，别的 agent 的任何构建或编辑都会读到半成品；更糟的是 amend 打的是**当前 HEAD**，
而 HEAD 可能在这几秒里被别人的新提交顶掉。

正确顺序：

```bash
# 1) 在独立 worktree 里做，共享工作区不动
git worktree add -b reorg-tmp /tmp/ya-reorg <X>^

# 2) 在 worktree 内重排；两个 editor 都要注入，否则会卡在等输入
cd /tmp/ya-reorg
GIT_SEQUENCE_EDITOR=/tmp/todo.sh GIT_EDITOR=/tmp/msg.sh git rebase -i <X>^

# 3) 校验（见下），然后带 old-value 断言原子切换
cd /path/to/repo
git update-ref refs/heads/main "$(git -C /tmp/ya-reorg rev-parse reorg-tmp)" <切换前的 main>

# 4) 收尾
git worktree remove /tmp/ya-reorg --force
git branch -D reorg-tmp
```

要点：

- `git update-ref <ref> <new> <old>` 的第三个参数是**期望的旧值**。main 若已被别人移动，
  命令直接失败——这正是想要的保护，不要省略。
- 整个重写期间共享工作区的文件没有被动过，别的 agent 不受影响；风险窗口只有最后那一次 ref 更新。
- `GIT_EDITOR` 必须注入。默认编辑器会挂住 `rebase --continue`（后台任务会一直 running 而不报错）。
- 想在冲突处改提交信息：把新信息写进 `$(git rev-parse --git-dir)/rebase-merge/message` 再 continue，
  比事后 amend 再重写一遍省事。

## 三条验收不变量

重排的语义是**只改历史形状，不改最终内容**。三条都要过：

1. **最终树必须一模一样**
   ```bash
   git diff --stat <old-head> <new-head>   # 必须为空
   ```
   这是最强的一条。它一过，就说明没有任何代码丢失或混入。

2. **无关提交的内容必须逐字节保留**
   ```bash
   git show <c> | git patch-id --stable
   ```
   把旧集合与新集合的 patch-id 各求一遍，做差集。剩下的差异应该**正好**是你有意改动的那些
   提交（被合并的、被 reword 的、被摘掉某段 hunk 的）。多出来一条就说明有东西被悄悄改了。

3. **目标测试实跑**，不是"应该没影响"。至少跑被改动目录对应的单测 target。

## 解冲突的基本原则

1. **用最终内容兜底**，不要手工拼：`git checkout <old-head> -- <path>` 直接取最终版。
   适用于"这一整个文件最终就是那样"的情况。
2. 冲突块若来自**你决定丢弃的那个提交**，把它整段删掉，但先确认旁边的 hunk 是不是别人的；
   一次删多会把相邻提交的内容一起带走（删完必须核对文件里还剩哪些用例 / 段落）。
3. 若某个提交的补丁与中间提交同文件、不同区域，重排通常能自动过；
   同一函数体内才需要人工介入。

## 判断"某提交是否还在最终树里"

**不要**用 `git show <c> | git apply -R --check`。后续提交只要碰过同一区域，反向 apply
必然失败，于是每个提交都报"已消失"——这个误报会把审计结论整体带偏。

正确做法：**按语义找结构标记**。

```bash
grep -n 'windowCenter' <file>        # 该提交引入的变量还在吗
grep -n 'TEST(' <test-file>          # 该提交加的用例还在吗
git ls-tree -r --name-only HEAD | grep <scene>   # 该提交加的资产还在吗
```

一个提交"无效"只有两种真凭据：它的语义在最终树里找不到，或者它已经被后续提交整体取代。
**做不到这两条，就不要声称它无效**——审计结论要能对回代码。

## 反面教材（都实际发生过）

- **在共享分支 amend，打到了别人的 HEAD**。别人刚提交的 commit 被你的 amend 顶掉，
  自己的改动变成一条挂在错误提交上的 fixup。amend 前必须核对 `git rev-parse HEAD`
  仍是自己的提交，且父提交没变。
- **`git reset --hard` 把自己的提交冲掉了**。文件改动会留在工作区（所以看起来"没丢"），
  但历史里的提交没了，`git log` 里查不到。reset 前先 `git branch <backup> <sha>`。
- **为了"干净"频繁小提交**。这本身比历史长更糟：读的人要跨十条提交拼一件事。
  合并的标准是"这个问题的答案在第几条提交里闭合"，不是"提交数越少越好"。

## 与其它 skill 的分工

- 只是拆文件 / 挪目录：`code-reorganize`
- 判断改动是否越界、提交前自检：`debug-review`
- 已经被推到远端的分支：不要重写，改用 `git revert`（`AGENTS.md` 的 Git 一节有判据）

## 细节参考

| 何时读 | 文件 |
| --- | --- |
| 共享工作区里提交（临时索引、混着别人 hunk、索引假象） | `references/shared-workspace.md` |

## 退出条件

- `git diff <old-head> <new-head>` 为空
- patch-id 差集正好等于有意改动的提交集合
- 目标单测通过
- 共享工作区 `git status` 与动手前一致
- 临时 worktree / 临时分支 / 备份 ref 已清理（或明确说明留着的原因）

# 共享工作区的提交纪律

多个 agent 共用同一工作区时，**索引和工作区都是共用资源**。这里的每一条都对应一次真实事故
（详见 `../../../memories/parallel_worker_amend_on_shared_branch.md`）。

## 禁区

- **不用裸 `git commit`、不用 `git add -A`**：会把别人已暂存的条目和在飞改动一起提交。
- **不用 `git reset --hard` / `git clean -fd` / `git stash`**：分别会抹掉、删除、卷走别人
  未提交的改动和新建文件。要丢弃改动就 `git diff` 看清楚后只给**自己的明确路径**；要清理未跟踪
  文件就 `rm` 自己建的那几个，不要用 `git clean` 扫全树。
- **不用 `git checkout -- .` / `git restore .`**：用 HEAD 覆盖整个工作区，别人的在飞改动一起没。
  只对自己明确的路径用，且确认该文件里没有别人的 hunk。

## 提交走临时索引

```bash
export GIT_INDEX_FILE=/tmp/<name>.idx
git read-tree HEAD
git add <只列自己的路径…>
git commit -F <msgfile>
unset GIT_INDEX_FILE
git read-tree HEAD          # 立刻同步真实索引，见下
```

**最后一行不能省。** 走 `GIT_INDEX_FILE` 提交时真实索引全程没被写过，它保存的是提交前的 blob，
于是 `git status` 把已提交的文件显示成第一列 `M`。这个"暂存"的实际语义是**把刚提交的改动回退
掉**：此时任何人裸 `git commit` 都会把整条线退回。判据：`git rev-parse :<path>` 与
`HEAD~1:<path>` 的 blob 相同 ⇒ 就是提交前版本。注意 `git status` 自己会刷新索引 stat 缓存，
索引 mtime 新**不能**当成内容新。

## 文件里混着别人的在飞改动

不要按路径 `git add` 整个文件（会把他们的 WIP 一起提交）：

- 简单情形：`git diff -U0 -- <file>` 里只留自己的 hunk，
  `git apply --cached --unidiff-zero` 进临时索引。
- 复杂情形（他们的 hunk 在上面、行号被推移）：从 `git show HEAD:<file>` 出发做自己的文本替换，
  再 `git hash-object -w` 得到 blob、`git update-index --add --cacheinfo 100644,<blob>,<path>`。

## 收尾核对

1. `git show --name-only HEAD` 只含自己的路径。
2. `git show --stat HEAD` 行数与预期一致。
3. 自己的区域 `git status --short` 干净，别人的改动仍原样留在工作区。
4. `git cat-file -e HEAD:<path>` 能查到，就不存在"文件被删"（第一列 `D ` + 第二列 `??` 是
   索引假象，`git add -- <自己的路径>` 修回来）。
5. `git status` 干净**不等于**文件都在版本库：被 `.gitignore` 静默吞掉的新文件根本不出现。
   新文件“在盘上但 `git status` 看不到”时先跑 `git check-ignore -v <path>`，见
   `../../../memories/ignore_rule_swallows_source_files.md`（未锚定的 `build*` 在 macOS 上把
   `BuildFoo.cpp`、`BuilderBase.h` 一起忽略）。

## 合并与重排

ff 合并 / rebase 前先确认工作区里没有别人的**未提交**改动，否则一次 fast-forward checkout
就会把它们盖掉。重写历史的姿势见 `../SKILL.md`。

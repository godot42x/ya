# 项目初始化与提交门禁

从空 clone 到能提交，以及每个 worktree 需要补什么。命令都从仓库根执行。

## 0. 一次性初始化（新 clone）

```bash
git clone <repo> && cd ya
./ya setup        # 锁定 Python 环境（uv.lock）+ 提交门禁 hook + 子模块/三方（macOS 另含 SDK）
./ya doctor       # 只读报告：哪些就绪、缺什么、用什么命令补
./ya cfg          # xmake 配置 + compile_commands
```

`./ya` 通过 `uv run --no-project` 起 `Script/ya_cli`：只读命令（`help`/`doctor`/`lint`）不会
隐式同步或下载任何东西，安装只发生在 `./ya setup`。解释器由 `.python-version` 声明（3.12），
第三方包由 `uv.lock` 锁定；提交门禁 hook、RenderDoc 诊断脚本、shader 生成器都消费同一套解释器
选择，不要用系统 `python3`。

## 1. 每一步做什么

| 命令 | 作用 |
| --- | --- |
| `./ya setup` | `uv sync --locked --all-extras`（`Script/ya_tools/environment/__init__.py`）→ 提交门禁 hook 安装/校验 → `setup_submodules.py`（Engine/Plugins 子模块）→ `setup_3rd_party.py`（LearnOpenGL / Vulkan-Samples-Assets 物化）→ `setup_vulkan_sdk_macos.py`（共享 SDK 链接）。幂等 |
| `./ya doctor` | 只读：uv / 声明的解释器 / uv.lock 与 pyproject 一致性 / 已装环境 / xmake / 编译器 / SDK / hook / 可选依赖组。缺什么给一条可执行命令，**不安装** |
| `./ya cfg` | `xmake f -c -y`、`xmake f -m <mode>`、`xmake project -k compile_commands`；linked checkout（`build/` 是 symlink）会拿到独立 build dir，避免混入主 checkout 的脏源码。**不再顺带跑 setup**：「缺什么」由 `./ya doctor` 回答，「配置构建」是这里唯一的职责；未准备好的 checkout 会直接得到 xmake 自己的 `packages(vulkansdk) not found` / `unknown target(utility.cc)`。结束时还写 `Engine/Saved/vulkan-debug.env`（配置图里的 SDK 决定、gitignored、给 `.vscode` 的 `envFile` 用）——那是「发布配置决定的产物」，不是环境安装 |
| `./ya vulkan-sdk-macos` | 只刷新共享 Vulkan SDK |
| `./ya lint` | 免构建检查表（`Script/ya_tools/checks/__init__.py`）：docs 索引、locale、路径、被忽略的源码、Python 全树解析、空 guard、worktree 自测与状态、include-case、module list、静态单实例、设计 token、compile probe、shader 源、bundle 自测、`test_web_package`、RPG 静态 validation。`--list` 列条目 |
| `./ya test --suite scripts` | 与 `./ya lint` 同一张表的套件形态；`scripts/<check>` 只跑一条（如 `scripts/rpg-validation`），`--list-suites` 打印依赖与成功判据 |
| `./ya ci` | 门禁阶段（commit gate + 同一张检查表）+ profile × linkage 矩阵 |
| `./ya ci --group gates` | 只跑门禁阶段（秒级，落地前跑这个） |

检查分三类退出状态，读汇总时不要把它们压成一种红：**ENV**（机器没准备好，行自己给出修复命令）、
**STALE**（生成物落后于源，按提示重新生成，不要改生成物）、**FAIL**（真回归）。

## 1.5 源资产导入开关（`--ya_import`）

源格式模型导入（Assimp / TinyGLTF）是**作者能力**，不是引擎模块：它由 `--ya_import` 控制，与 `-m debug/profile/release` 无关
（debug 的 game 仍是 game，release 的 editor 仍是 editor）。

| 取值 | 含义 |
| --- | --- |
| `auto`（默认） | 跟随产品形态：editor 产品带 importer，game 产品不带（这就是出货形态） |
| `on` | 强制带上，用于**视觉验证**：截图/行为管线用 game 壳跑 `.fbx/.gltf` 源资产 |
| `off` | 强制不带，用于证明能力缺失时行为诚实 |

判断逻辑只有一处：`xmake/Modules.lua` 的 `ya_has_model_import()`，三处门控（`Engine/Source/Source.xmake.lua` 的 include、
`Engine/YA.xmake.lua` 的聚合依赖、`GameRuntime/xmake.lua` 的 shell 链接）都问它。宏 `YA_WITH_MODEL_IMPORT` 由
`ya-resource-import` 以 public 发布，`AppLifecycle.cpp` 用它决定是否 `installBuiltinModelImporters()`；不带 importer 的构建
在加载源资产时会明确报 `this build carries no model importer`，**不会静默渲染空场景**。

- **agent worktree 的 bootstrap 默认带 `--ya_import=on`**（`ya_worktree.py` 的 `xmake f`）：视觉验证需要它，忘传就会明确报错而不是静默出空图。
- 出货/CI 保持 `auto`；门禁 `Script/ya_tools/checks/check_module_list.py` 会断言：配置解析为"不带 import"时
  `ya-resource-import` 不在配置好的构建图里，反之必须在。
- **切回 auto 必须显式清空**：`xmake f --ya_import= -y`（或 `xmake f -c` 重配）。已写入的 `on/off` 会一直粘住，
  而 `--ya_import=auto` 会被 xmake 以 `cannot set readonly config` 拒绝（值等于声明默认值时的 xmake 行为）。

## 1.6 忽略规则守卫（`ignored_source_lint.py`）

`.gitignore` 的规则也能吞掉**源码**：文件在盘上、构建的目录 glob 照样编译它、`git status` 却不显示，
提交时静默丢掉（未锚定的 `build*` 在 macOS 上命中了 `Builder...cpp` 就是这么发生的，见
`../../../memories/ignore_rule_swallows_source_files.md`）。`./ya ci --group gates` 因此跑
`Script/ya_tools/checks/ignored_source_lint.py`：枚举 `git ls-files -o -i --exclude-standard`，筛出**代码**后缀
（`.c/.cc/.cpp/.cxx/.h/.hpp/.mm/.lua/.py/.slang/.hlsl/.glsl` 等），命中即失败，并逐条打印路径 +
定规则的 `.gitignore` 行（`git check-ignore -v -z --stdin`：路径原样回读，含空格/中文也能报出真规则）。

**`.md` 不在监控范围**，这是有意的：plans / notes / worktree 记录是被有意忽略的产物，把它们报成
“丢失的源码”是误报（第一版就这样在 main 上报了 19 条 `.md`，把 gate 堵死）。这里只守构建/运行时
真正消费的代码，不要再把 `.md` 加回来。

白名单是脚本里的 `WHITELIST` 数据，每条带理由（`build/`、`build_cache/`、`.cache/`、
`Engine/Intermediate/`、`Engine/Saved/`、`Engine/Shader/Slang/Generated/`、`Engine/ThirdParty/`、
`Package/`、`__pycache__/`、测试 scratch 根）。新增条目必须写理由，**不要用通配把整类源码放过去**。

## 2. worktree

```bash
uv run --python 3.12 python Script/agent/ya_worktree.py status          # 先看有没有 idle/stale 槽位
uv run --python 3.12 python Script/agent/ya_worktree.py new <line>      # 没有可复用的才建（含 bootstrap）
uv run --python 3.12 python Script/agent/ya_worktree.py claim <line>    # 接手既有槽位（--force 仅当对方已消失）
uv run --python 3.12 python Script/agent/ya_worktree.py release <line>  # 结束立刻释放
uv run --python 3.12 python Script/agent/ya_worktree.py repair --path <wt>   # 就地修第三方/插件
```

bootstrap/repair 的当前子模块布局、SDK 与缓存行为见 [worktree-first](worktree-first.md)：gitlink 路径是真实检出，每个 checkout 自带模块仓（本地 clone），不使用软链接、skip-worktree 或共享模块仓。`claim` 也会核对 hook。

## 3. 提交门禁判据

门禁由 tracked commit-msg hook 和 CI 的 range audit 执行：

- subject 为 `[module] message`，不超过 72 个字符，不能包含字面 `\n` 代替换行。
- 独立文档、设计和工具修正允许提交，不需要环境变量或 Docs-only trailer。
- 规则生命周期：--list-rules 看现有规则与状态，--rule-stats <range> 看命中/豁免；新规则候选来自 review 对纠正 diff 的判断（见 [code-review](../../code-review/SKILL.md) 的《从纠正到规则》），ya_lint_candidates 只索引已知形态。
- 同一张 counter-example 规则表由 `./ya lint --only commit-gate` 以 `--worktree` 模式套到当前工作区（含未跟踪的源文件）：规则在编辑时就报红，不会等到提交才第一次出现。
- 改到指导入口或适配文件时运行文档结构检查；覆盖根入口、skills、Cursor 与 Copilot。检查读取当前 checkout，不是完整的 staged 内容快照，也不验证语义。
- `.githooks/` 与可直接执行的 agent 脚本在索引中必须携带执行位。
- Shader、RHI、Render2D 源码改动保留 Vulkan 验证声明（这些目录内仅改 Markdown 不触发）：

```text
Verified: vulkan=<实际复跑命令> exit=0
```

无需运行的改动可写 `Verified: exempt <具体原因>`。门禁只检查声明格式，不能识别虚构命令或证明运行结果；提交者仍需实跑并保存相应日志。当前不要求未构建的 OpenGL 后端；历史两后端均成功的声明仍可解析。
真实 capability 验证可按需要运行 `uv run --python 3.12 python Engine/Test/Integration/capability_gate.py --backend vulkan --strict`，它会检查运行、构建证据和实际后端；不要把消息 trailer 当成它的替代。

## 4. 症状 → 处理

| 症状 | 原因 | 处理 |
| --- | --- | --- |
| `unknown target(utility.cc)` | `Engine/Plugins` 子模块为空 | `ya_worktree.py repair --path <wt>` |
| `packages(vulkansdk) not found` | 共享 SDK 链接未建 | `./ya vulkan-sdk-macos` |
| 提交没触发门禁 | `core.hooksPath` 未设，或 worktree 的 base 早于 `.githooks` | `./ya setup`（幂等，会安装并校验）；base 太旧则 rebase |
| `cannot import json5` / `No module named PIL` | 没跑 setup，或环境早于 uv.lock | `./ya setup`；`./ya doctor` 会指出是哪一组 |
| `uv is not on PATH` | uv 是外部前置 | 装 uv（文档链接），再 `./ya setup` |
| `fatal: not a git repository: .../modules/...` | 物化目录残留 `.git` 文件指针 | `repair --path` |
| 构建混入主 checkout 源码 | linked checkout 继承了 `build/` symlink | `./ya cfg`（会自动给独立 builddir） |
| 场景里的 `.fbx/.gltf` 不出现，日志有 `this build carries no model importer` | 构建没带源导入（game 产品 + `ya_import=auto`） | 视觉验证用 `xmake f --ya_import=on -y` 重配并重建；不要改代码绕过 |
| 改完 dylib 后启动即 `rc=134`（SIGABRT），日志末尾只有 `Inheritance Quit` | 只重建了动态库，`ya-runtime` 还是旧可执行文件 | 重建可执行文件：`./ya b ya-runtime`（或 `./ya build`） |

## 5. 日常命令

```bash
./ya cfg
./ya run HelloMaterial
./ya run-editor HelloMaterial
./ya test --target ya --filter Suite.Test
./ya ci --group gates
xmake b TargetName
xmake r TargetName --gtest_filter='Suite.*'
xmake ya-shader
```

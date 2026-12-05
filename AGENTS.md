# YA Engine

本文件提供跨任务约束和最小项目上下文。按需读取相关文档，不预读全部 skills、memories 或计划。

## 项目与入口

YA 是 C++20 游戏引擎，使用 XMake、EnTT、Lua/sol2 与自定义反射。两个渲染后端（Vulkan、OpenGL）**默认同时编进同一份产物**，运行时由启动参数选择（`--render-api`，引擎默认 Vulkan），换后端不需要重新构建；只有确实要把某个后端从产物里去掉时才显式关掉（`--ya_opengl=no`）；`RHI/Backend/OpenGL/` 是活跃的 compatible 后端，不是历史残留，但能力仍以当前构建目标与设备事实为准，不代表 GL/GLES/WebGL 已全面可用。

```bash
./ya setup
./ya doctor
./ya cfg
./ya b ya-testing
./ya test --target ya --filter Suite.Test
./ya run HelloMaterial
./ya run-editor HelloMaterial
./ya control status
```

- 日常构建、测试与运行优先走 `./ya`。它与 `Script/agent/ya_build.py` 共用构建服务，管理 checkout 状态、机器槽位与并行度；不要用并行裸 `xmake b` 绕过它。
- Python 脚本使用 uv 和仓库指定的 Python 环境；不要依赖系统解释器。安装用 `./ya setup`，环境检查用 `./ya doctor`，配置用 `./ya cfg`。
- 引擎截图、输入与实例管理走 `./ya control`。原生方法使用 `control call --method`，例如 `capture_screenshot`；脚本命令不带该开关。只清理本任务拥有的实例。
- 多 agent 写代码或构建时优先使用各自的持久 worktree。先查看、复用槽位，结束释放归属；机器预算、checkout lease、桌面锁与回收详见构建 skill。共享 checkout 的提交必须有单一 owner。
- 构建权由 checkout owner 记录强制：同一 checkout 只允许它的 owner 构建，外人会在等锁前被拒；`./ya b --claim-owner` 显式接管（见构建 skill 的「checkout 构建权」）。

## 查找与路由

- 先查 [代码索引](.agent/code-index/README.md)，再搜索相关源码、公开类型与调用方；索引未收录不代表能力不存在。新增、迁移、重命名或删除能力时同步所属模块页。
- 不确定用哪个 skill 时，读 [skills 索引](.agent/skills/AGENTS.md)：按“我正在做什么、看到了什么”选，不按模块名。一个任务默认只进一个主 skill，所以**跨 skill 的结论必须在本文件给全**，不要指望在 skill 里翻到。
- 设计规则见 [架构契约](.agent/architect/README.md)。区分已批准规则、目标状态与源码偏差；不把现状自动追认为设计。已批准条款的规则正文和状态变更遵守该目录的批准约定。
- 计划工作先读 [plan/AGENTS.md](.agent/plan/AGENTS.md)。历史故障按需查 memories，历史记录不自动代表当前能力。
- 结果不对但没有报错时（截图全同、开关打开了画面没变、构建成功却还是旧画面、门禁拦提交），先查 [症状 → 规则](.agent/AGENTS.md) 那张表，再开始排查。

## 会静默错的三件事

这三条不用点开任何文档就该知道。写在这里的理由只有一个：错了不报错，只是结果错。

- **编辑器可执行文件是 `ya-runtime`，`ya-game-editor` 是库。** 改了 `Engine/Source/Framework/Render/**` 之后只建库不建 exe，`control start` 会以 `<target> is out of date with this build` 拒绝，绕过它则截到的是旧二进制的画面。最小构建集与 `--build` 见 [ya-build](.agent/skills/ya-build/SKILL.md) 核心规则第 7 条。
- **两张图完全相同时，先怀疑二进制或开关没进渲染侧，不要读成“没有回归”。** 同状态连拍两次本来就该相同；两个**不同**状态也相同，才是问题。
- **提交门禁对 `Engine/Shader/**`、RHI、`Render/Render2D` 的改动要求正文里有一行可复跑的验证**：`Verified: vulkan=<命令> exit=0`（或 `Verified: exempt <理由>`）。格式与豁免见 [project-init](.agent/skills/ya-build/references/project-init.md)。

## 文档维护

- 架构条款写 architect，稳定操作流程写 skills，历史事故写 memories，阶段目标与状态写 plan，一次性审查写 [review](.agent/review/)。
- 根入口只保留跨任务约束；完整路由只维护在 skills 索引。专题细节通过 references 按需展开。
- skill 与 reference 需要及时维护(总结、分类或者拆分)来避免无限膨胀。链接应相对文档可解析；稳定指导引用源码路径和符号，不维护签名清单或易漂移的行号。
- 文档检查是结构检查，不能证明语义或能力正确。改后运行 `./ya lint --only docs-index`；涉及工具逻辑时再跑相应回归。

## 工程判断

- 已有扩展点合适就复用；新增抽象依据职责、变化边界和维护收益判断。不以复用次数、函数行数、净删行数或提交数量代替判断。
- 区分权威状态与派生数据。缓存、快照和序列化表示可以存在，必须明确来源、更新、失效与持有关系，避免需要手动同步的平行权威。

## 项目约定

- XMake 是唯一构建系统；新增 agent 工具优先 Python (跨平台)
- 生成文件通过生成链修改。Shader-facing C++ 布局以 Slang 生成头为准，不手写 UBO、SSBO、push constant 或 indirect command 镜像结构。
- 一个公开头只有一个物理公开路径：模块 `0_include/<Module>/...`；include 使用公开路径。
- 坐标系: 3D 使用右手系（X-right、Y-up、Z-backward）；2D 使用左上原点（X-right、Y-down）。
- 日志使用 `YA_CORE_TRACE/DEBUG/INFO/WARN/ERROR/ASSERT`。命名、成员先于方法、`using` 等风格见 C++ skill；排版以 `.clang-format` 为准。
- 当前没有对外 release，资产格式不维护旧读路径、迁移工具或 legacy 别名。改格式时同步内容和消费者；若任务需要改变这一前提，先明确范围。
- 编译会输出很多噪音，一个warning会重复无数次，造成build日志过长，浪费token。需要定时处理这些warning（是设计原因的可以直接干掉，否则向用户提案说明）。此外 build log 应该按需读取，而不是全文一起读

### 注释相关
克制注释的生成，海量的注释并不能提升可读性，并且会作为后续重构的阻碍（让人觉得应该向像注释里写的那样设计）。
好的代码应该能够：从namespace、类名、函数名、参数列表就能够以极高的可读性让人明白这是个什么东西，能够轻易理解而不用跳到定义的地方去读注释,
而不是用 莫名其妙的命名 + 奇怪的文件命名来实现，然后再补上一堆注释。

## Rules
- 自我迭代: 项目的 agent files 需要不断维护与自我迭代。能够复用的工具、方法、流程、文档、约定等都应该被提炼出来，形成可复用的技能和约定。避免重复造轮子。
- 禁止在tick中打印日志，这样会让log无法查看。仅允许临时debug用日志，用完需立即移除
- 所有修复都应该有完整可复现的方法。验证一个bug修复或者探索修复方式应该： 先实现能够观测到这个问题的场景/工具链接 -> 能够复现的场景。既然问题能 100% 能被复现和感知，那就是 100% 可处理的。



## Git

- 提交只在任务要求或既有授权范围内进行。标题为 `[module] 做了什么`，不超过 72 个字符；正文以markdown形式结构化说明问题、选择与必要验证，不复述 diff。 
- 一个提交围绕一个可验收目标。实现相关的计划状态通常随实现更新；独立的文档、设计、工具或格式修正可以单独提交，不按扩展名推断虚假进度。
- GPU 相关改动的 `Verified:` 格式和豁免见构建 skill 的提交门禁说明；它是可复跑的验证声明，门禁不会执行或证明声明里的命令。
- 车道分支先 rebase 到 main 之上，再用 `git merge --ff-only <branch>` 落地：main 是分支的祖先时这是快进，不产生双亲提交，图上仍是一条直线。**禁止的是合并提交，不是 merge**——`git merge` 不带 `--ff-only`（或 `--no-ff`）才会把两条时间线交错成一个双亲提交，那才是 review 时要自己对齐时间线的原因。
- 落地前先留 `refs/backup/<主题>`，落地后用 `git diff <改写前 tip> <rebase 后 tip>` 证明树内容零差异；判据是 `git rev-list --parents -n1 <tip> | wc -w` 等于 2（只有一个父提交）且 `git rev-list <branch> --not main` 为 0。
- 改写历史后必须把**标签与备份引用**一起指到重写后的提交：旧链只要有任何一个 ref 可达，它就会继续出现在图上，看起来仍是分叉。标签用 `git tag -f -a <name> <新提交> -F <旧正文>` 重指；只在会话内临时用的 `refs/backup/*` 把旧 hash 写进记录库后删掉，别让它长期当第二张图。判据是 `git rev-list <所有 recovery 标签与车道分支> --not main | wc -l` 等于 0。
- 改写历史仅限已确认属于自己、未发布且无人依赖的历史，并保护工作区和索引。共享、已发布或归属不明的提交保留历史，用后续修正或按目标 revert；不要把“历史干净”当作改写他人提交的授权。
- 独立 worktree 使用显式路径暂存并检查 staged diff。共享 checkout 先明确提交 owner 和已有 staging 归属；归属不清时在独立 worktree 形成提交。不得无条件运行 `git read-tree HEAD` 清掉原索引选择。
- 不用全仓 restore、reset-hard、clean 或 stash 处理混有他人工作的 checkout。重写历史与共享提交的具体步骤见相应 skill。


## 项目记忆

### Windows 构建

- VS 2022 Professional + MSVC 14.44，clang-cl 在 `C:\Program Files\LLVM\bin`，xmake 3.0.2，VulkanSDK 1.4.321.1。
- Python 环境用 `D:\dev\ya-env`（外部 venv，High IL），`UV_PROJECT_ENVIRONMENT` 指向它；仓库内 `.venv` 曾被代码沙箱污染。
- 构建命令：`xmake f -c -y` 然后 `xmake b ya-runtime`；走 `ya` 时需要 `YA_CHECKOUT_OWNER=local:dexzhou`。

### 代码沙箱 ACL 污染（Codex CLI 的历史 bug）

- 成因：Codex CLI 的 Windows 沙箱会建 `CodexSandboxUsers` 组（成员 `CodexSandboxOffline/Online`），并在它操作过的目录上留 `Mandatory Label\Low Mandatory Level`、`Everyone:(CI)(DENY)(DC)`、以及一条 `CodexSandboxUsers:(RX)`。它假定自己独占目录，没考虑用户的 checkout 在树下长期存在。
- 范围判据：只有 Codex 碰过的树带标签。2026-12 实测 `C:\Users\dexzhou\1\**` 有，`D:\dev`、`C:\Users\dexzhou\Temp`、`C:\VulkanSDK` 干净——所以是逐路径写入，不是全局策略。
- 症状：`xmake` 里 `os.vrunv` 报 `Permission denied`，`find_tool("uv")` 返回 nil，表现为"随机"失败。**与项目代码无关**，因为 `vrunv` 用管道句柄建子进程。
- 定位：`icacls <path>` 看 `Mandatory Label` 是 Low 还是 Medium。决定性判据是交叉复制——同一份 venv 内容换到未污染目录即正常，内容无关、位置决定。
- 修法：`/remove:d Everyone`、`/remove "DEXZHOU-PC0\CodexSandboxUsers"`、`/inheritance:e`、`/setintegritylevel Medium`，再 `/setintegritylevel Medium /T /C /Q` 递归。残留的 `CodexSandboxUsers:(RX)` 只读 ACE 无害，可留。

### 导出契约（Windows 必须显式 dllexport）

- 一个导出宏只能属于一个 target。多个 target 共用会让 `ya_std_module` 的 interface 传播把后者的 `BUILD` 覆盖成 `IMPORT`，该 DLL 导出 0 个符号。现为 `YA_GUI_API`(widgets) / `YA_GUI_HOST_API` / `YA_GUI_COMPOSE_API` / `YA_GUI_TOOLING_API`。
- 嵌套类型不继承外层类的 dll 接口，需自己标宏（如 `UIMenu::FItem`、`ScriptApiRegistry::Error`）。
- 类的实现必须在声明它的模块里，否则该 DLL 无法导出它的 vftable/析构（`IFrameBuffer`/`Texture` 已从 `ya-rhi-backend-common` 移回 `ya-rhi/Core`）。
- 内联 `= default` 的析构不会进导出表，跨 DLL 使用需改为 out-of-line 定义（`IAssetSlotSource`、`Text2DComponent`）。
- 只做实现、不对外暴露 API 的 target 应为 static（`ya-resource-loader`）。
- C 单头库（stb_image）没有导出宏，无法跨 DLL，使用者各自编译实现。

### MSVC 严格模式坑

- `NOMINMAX` 必须是工程级全局 define，否则 `ya-game-runtime` 这类独立 target 拿不到。
- 指定初始化器必须按声明顺序（C7560）。
- 持有 move-only 成员（`unique_ptr`、观察者 token）的类要显式声明移动、删除拷贝，且规则放在 `public:` 之后；`unordered_map::operator[]` 要换 `try_emplace`。
- `std::filesystem::path::native()` 在 Windows 是 `wstring`，与 `char` 字面量比较会失败，用 `generic_string()`。
- `isMetaPressed()` 只在 `__APPLE__` 下存在，跨平台用 `isPrimaryModifierPressed()`；`GUIApplicationMenu.h` 整个是 `__APPLE__`-only，调用点要加 `#if`。

### 分配器

- `MallocAllocator` 是进程级分配器，普通分配必须走 `std::malloc`，返回的指针要能被第三方镜像的 `free()` 释放；只有超 `max_align_t` 的对齐才用 `_aligned_malloc`，并登记在 POD 槽表里配对 `_aligned_free`。
- 静态初始化期的对象不能用会分配内存的容器（`std::unordered_set` 会回调 `operator new` 造成自举失败，表现为所有 DLL 报 `0xC0000142`）。

### Asset Derived 与 import 工具链（未闭环）

- 运行时报 `AssetRef: cannot decode '<uuid>' (type 'material'|'Mesh'|'Skin'|'Animation') has no Derived product`，是 Derived 缓存缺产物，不是资产损坏。HelloMaterial 实测 169 次（material 83 / Mesh 83 / Skin 2 / Animation 1）。
- `./ya asset import --all` 在 Windows 走不通：`Script/ya_tools/build/targets.py` 的 `query()` 依赖 `xmake show -t <target> --json`，而 **xmake 3.0.2 只有 `-l --json` 出 JSON，`-t --json` 输出纯文本**，于是抛 `TargetQueryError`。这是版本差异，不是配置问题。
- 绕过 `ya` 直接调 `build/windows/x64/release/ya-asset.exe` 时，**含 images 的 .gltf 会 0xC0000409 崩溃**（去掉 images 段即正常）。崩溃发生在 `GltfAssetImporter::import` 入口探针之前，尚未定位。
- **`import --all` 的报告是 `std::printf`，在 pwsh 管道/重定向下会被吞掉**，看起来像"零输出、什么都没干"。判断是否真的执行要看 `--force` 后 `Derived/` 的文件数变化，或临时改用 `fprintf(stderr)`。曾因此误判成"没进入导入循环"。
- 排查中动过的东西：`Import/STB.cpp`（新增，本地编译 stb_image 实现）、`Import/xmake.lua` 改成 `add_files("**.cpp|STB.cpp")` + 单独 `unity_ignored`。**删掉 `build/.gens/<target>` 会让 xmake 状态损坏**（C1083 unity_xxx.cpp 缺失）；正确做法是同时删 `build/.deps/<target>` 与 `build/.objs/<target>` 再构建。
- 构建前确认没有残留 `ya-runtime` 进程占用 DLL，否则 clean 会报 `Permission denied` 而失败。

### 日志：一次运行必须被看到

- `./ya log [文件] [--noise] [--json] [--fail-on fatal|warn|never]` 把一次运行压缩成**按签名去重的可执行行**：Error/Assert 与 VK 校验错、VNDB、device lost 归为 `fatal` 必显；Warn 去重后显示（保留首次原文与折行续行）；已知环境噪音（`VK_EXT_DEBUG_UTILS` 不可用、swapchain out of date）单独计数，默认折叠。实现是 `Script/ya_tools/logscan.py`。
- **签名折叠**把数字、指针和 6 位以上地址替换成 `N`/`0xP` 再比对，否则同一句告警每次出现都是一条新签名。**折行续行**（诊断的原文行、`^~~~` 标记）会并入上一条，丢掉它们就等于把告警的理由丢掉了。
- `./ya run` 与 `./ya run-editor` **结束时会自动打印 `[run] <日志摘要>`**，所以跑完项目不必再手工翻日志。判据是出现 `WARN (n signature(s))` 段；显示 `clean: nothing to act on this run` 才是真的干净。
- 历史坑：探针日志曾把一次启动写成 13.9 万条 Warn（`[PROBE-SKYBOX]` 占 17372 条），把 3 条真实问题完全淹没。**tick 内不许打印日志**这条规则的由来就在这里；临时探针用完立刻删。

### 天空盒

- HelloMaterial 的天空盒来自 6 张引擎侧 JPG：`Engine/ThirdParty/LearnOpenGL/resources/textures/skybox/{right,left,top,bottom,front,back}.jpg`，场景里以 `Engine://ThirdParty/...` 引用；对应场景是 `Content/Scenes/SkyboxProbe.scene.json` 与 `EnvProbe.scene.json`。
- 日志判据：`StateTransition[Skybox] 1->2->4 (cubemap source resolved)` + `Created cubemap: SkyboxCubemap (2048x2048x6)` + 6 条 `Async texture ready ... (2048x2048)` 表示资源链路完好；此时若画面仍异常，问题不在 asset import。
- `App_FallbackSkybox/Irradiance/Prefilter (1x1x6)` 是最初占位，后续会被真实资源替换，不能仅凭它出现在日志里判定失败。
- **实测症状（2026-12-05，专用场景取证，稳定复现）**：`SkyboxProbe.scene.json`（只有 Skybox + Camera，无 terrain）激活后，viewport 截图**逐条带扫描 10 段，不透明像素占比全部 = 0.0%**，天空区 RGB ≈ (0–6)。即天空盒**一个不透明像素都没画**。连拍两张 sha256 相同（`F91FFE83…`），排除首帧未就绪。
- 同时日志显示资源链路是好的：`StateTransition[Skybox] 1->2->4`、`Created cubemap: SkyboxCubemap (2048x2048x6)`、环境 DS 已从 fallback 升级到 `CubeMap_SkyboxCubemap`。**资源就绪 ≠ 画出来**，两者必须分开验证。
- 渲染准入在 `EnvironmentLightingProcessor::SceneWork::noteSkyboxContribution`：需同时满足 `resolveState == ESkyboxResolveState::Ready` 与 `hasRenderableCubemap()`，结果进 `readySkyboxes`；`findFirstSceneSkyboxState` 只读这个列表。`DeferredRenderPipeline`/`ForwardViewStage` 里的 `view<SkyboxComponent, MeshRendererComponent>` **只是覆盖 mesh，不是准入条件**（默认已给 `_defaultSkyboxMesh` / Cube），场景里 Skybox 没有 MeshRendererComponent 属正常。
- **真正根因（已修复）**：`DeferredFrameResourceSet.cpp` 与 `ForwardFrameResourceSet.cpp` 的 skybox frame DSL 把 binding 0 声明成 `stageFlags = EShaderStage::Vertex`，而 `Skybox.slang` 的 **fragment** 阶段在读 `uFrame.proj` / `uFrame.view`。Vulkan 下 descriptor 对未声明的 stage 是未定义值，fragment 读到全零 → `1.0/proj[0][0] = inf` → 采样返回空，**画面上一个像素都不写**。macOS 走 MoltenVK 容错所以一直正常，这是纯 Windows/Vulkan 差异。修法：两处都改成 `EShaderStage::Vertex | EShaderStage::Fragment`。
- 排查中被排除的假设（都实测过）：准入条件（`ready=1`）、深度测试（把 `sv_position.z` 从 1.0 改成 0.0 画面零变化）、面剔除（`cullMode=None` 画面零变化）。**这些都不必再试**。
- **踩过的坑**：`--scene=` 启动参数只让 `SceneSerializer` 加载文件，编辑器里 `ya.scene.get_active()` 仍可能是 null，此时 Hierarchy 为空、视口全黑，截到的是空场景。必须用 `ya.scene.load('ProjectContent://Scenes/X.scene.json')` 真正激活后再截图。脚本 API 在 `eval_js` 里通过全局 `ya` 访问，方法名是 `ya.scene.get_active`（下划线），不是 `getActive`。
- **原生截图对照法（判定"工具链是否有问题"的决定性手段）**：`SetForegroundWindow` + `CopyFromScreen` 在本机会失败（抓到自己终端窗口），必须用 `PrintWindow(hwnd, hdc, 2)`，并在**同一个脚本里**枚举窗口、取 hwnd、截屏，跨调用传 hwnd 会拿到过期句柄。判据：原生截图与 `capture_screenshot` 的天空区都显示"零像素"，说明工具链没骗人，问题在渲染侧。
- **读图必须看 alpha**：viewport 截图是 RGBA，天空盒缺失时表现为**全透明**而不是黑色或白色。`convert('RGB')` 会把透明区当黑，用 `read_image` 看又会渲染成白，三个观察互相矛盾。判据一律用 `alpha>245 的占比`。
- 复现路径：`ya-runtime.exe --ya-project=<proj> --editor --automation-control-port=<port>`，然后经 `ya_tools.control.rpc.RpcClient(port).method("capture_screenshot", {"target":"viewport","warmup_frames":90})` 出图。`--automation-control-port` 默认 0（禁用），不加它 `ya control status` 永远看不到实例。

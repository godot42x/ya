# macOS CI：先记录，暂不实施

Status: **暂缓**（2026-12-07 提案）。构建体量太大，当前不引入 macOS runner；等全量构建时间或 CI 预算可控后再启动。

## 为什么需要它

2026-12 的 Windows 适配改动了 100 多个文件。大部分问题不是业务逻辑，而是"在 Windows 上能编、
换 macOS 就挂"的形态：缺 DLL 导出、MSVC 与 Clang 的初始化器/前向声明差异、POSIX-only 头、
x86 intrinsic、include 大小写。`./ya lint` 已经能拦住其中编译期可判定的几类（见
[cross-platform](../skills/cross-platform/SKILL.md)），但拦不住行为差异、缺符号、包/SDK 差异。

只在 Windows 上构建，等于把 macOS 的首次编译推迟到下一次换机器；那时再修，代价和这次一样。
真正的防线只有一条：在 macOS 上定期构建并跑测试。

## 已经确认的事实

- **Windows 上的 xmake 不能交叉编译出 macOS 产物。** `xmake f -p macosx -a arm64 --toolchain=clang`
  会显示配置和构建成功，但链接产物是 PE/COFF；本机 clang 没有 Apple SDK 与 Apple libc++。
  `xmake f -p macosx` 不能作为 macOS 门禁。
- 真交叉需要 Xcode SDK + osxcross（或等价 clang/sysroot），并且 SDL3、freetype、MoltenVK、
  assimp 等包都要有 macOS 产物；即使编出来，测试仍要 macOS 才能跑。
- 本机全量 Windows 构建的耗时瓶颈在第三方包与引擎全量编译，不在 lint；CI 上同样会受这个约束。

## 建议的 CI 形状（未来）

平台：GitHub Actions `macos-14`（arm64），单 job，先限制 concurrency=1，避免多分支同时烧构建时间。

阶段化落地，每阶段单独验收，不一次上全量：

| 阶段 | 内容 | 目的 |
| --- | --- | --- |
| 1 | 手工在任意 macOS 机器跑通 `./ya setup && ./ya cfg && ./ya b ya-testing`，记录耗时与配置 | 确认冷启动成本和 SDK 前置，不写 CI |
| 2 | nightly job：`setup + cfg + b ya-testing + lint --stage all` | 先抓编译/lint 回归，不跑窗口测试 |
| 3 | 加 `ya-testing` 的非窗口用例 | 抓链接、反射、资源导入等运行期差异 |
| 4 | 加 `ya-windowed-test`（若 runner 有可用窗口会话） | 抓 GL/MoltenVK 与窗口层差异 |
| 5 | 对 `Framework/Core/Os/**`、`xmake/**`、公共头的 PR 增加 macOS required check | 把最易漂移的边界变成合并门禁 |

缓存与成本：

- 缓存 `~/.xmake/packages` 与 `build/.gens`，key 用 xmake 版本 + `xmake.conf` 的 plat/arch/mode；
- 只跑受影响目标，不在每个 PR 上做全量矩阵；
- 先用 nightly 观察稳定性，稳定后再决定是否给关键路径加 required check。

## 启动前需要回答的问题

1. macOS 冷构建实际需要多久？是否能在 runner 的 job 时限内完成？
2. `ya setup` 在 macOS 上是否需要额外的 MoltenVK/SDK 步骤，现有脚本是否幂等？
3. `ya-windowed-test` 在 GitHub macOS runner 上能否拿到窗口会话；拿不到就停在阶段 3。
4. 包缓存的命中率如何；否则每次 nightly 都是全量，成本不可接受。

## 当前替代措施

在 CI 落地前，保留并依赖这些静态门禁：

- `./ya lint --only arch-boundary`：x86 intrinsic 必须有架构守卫；
- `./ya lint --only platform-boundary`：OS-only 头/API 必须在平台守卫或 `Framework/Core/Os/` seam；
- `./ya lint --only include-case`：C++ 与 xmake include 的大小写、反斜杠、绝对路径；
- `./ya lint --only export-contract`：DLL/dylib 导出契约；
- 换机器时的固定流程见 [cross-platform](../skills/cross-platform/SKILL.md) 的「切换设备后的处理流程」。

这些检查降低概率，但不构成"macOS 可构建"的证据；本提案的目的就是不把这一点忘掉。

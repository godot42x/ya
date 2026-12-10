# 当前状态（直接改写，不追加历史）

更新于 2026-12-10（台账 281/135，GUI A 档进行中）。主线是能力找回（旧实现线 → main）；其余都是支线。逐行对账与提交号在记录库的 `tracking/`，本文件只写能力级结论。

## 三条并行线

| 线 | 现在到哪 | 卡点 / 下一步 |
| --- | --- | --- |
| **A 主线找回** | 台账 844 行：covered 281 / pending 135 / skip 156 / done 98 / dropped 90 / example 72 / processed 12。135 条待办分三档：A 直接可做 13、B 需设计 45、C 被阻塞 77（托盘 60、web/wasm/WebGL2 13 等）。A 档剩 GUI 11、SSR 验收场景 1、托盘空闲合同 1。GL 线已收尾：设备普查五类、十分钟 soak 逐类判平、像素断言成审计行、字体图集页泄漏修复 | 下一批：GUI A 档剩余 11 条；之后 SSR 场景与剩余 B 档；脚本/网络/托盘与门禁最后 |
| **B 支持面对账** | 93 条判完：lost 48 / moved 41 / 不适用 4。4 个整栈今天完全不存在且没有「决定不做」记录：托盘 9、网络 7、HTTP 3、能力位 1 | 按能力 join 台账，再给 4 个整栈定性 |
| **C 双端验收证据** | 基线机制已收口，矩阵重拍后 **0 个结构级**：identical **3**（ShadowCornerProbe / SurfaceSidedness / SurfaceState）/ numeric **6**（peak ≤ 1、px>8 = 0，含 `AssetClosure` 与 `HelloMaterial`）/ 单像素离群 **2**（ShadowCascadeHigh/Farther，peak 186 但 1–2 px，既有项）。`AssetClosure` 从 137584 像素降到 `px>8=0 peak=1`，真因是 GL 渲染目标丢 mip 层级 | 保持；新截图判据按新配方 |

## 排期（按依赖分批，每批 1–2 天量级）

| 批次 | 内容 | 为什么在这个位置 |
| --- | --- | --- |
| 第 0–2 批（已完成） | B 收口与 `AssetClosure` 亲验；测试族 `631`/`641`/`642`/`646`（`636`/`647`/`648` 留「未核验」）；`800` 材质池；`433`/`543`/`568` 工具链 | 台账 254 covered 的来路 |
| 第 3 批（进行中） | `626` 索引采样 + 档位落地：先出 tier → capability 表与选择入口，再把 sampling profile 作为它的一个轴；第 1 步只加生成器与契约 include | 两件事共用同一张表与同一个入口，分开做会造第二个真相 |
| 第 4 批（进行中） | A 档清账：38 条已逐条核过，9 条写回 covered（`135`/`338`/`647`/`650`/`653`/`672`/`699`/`701`/`825`）；8 条真缺口（`97`/`119`/`547`/`565`/`805`/`330`/`636`/`705`）；3 条需设计（`218`/`589`/`648`/`748`/`767`）。GUI 14 条已完成 3 条（`505` 派发安全点、`480` 裸 handler 收口、`481` 编辑提交持节点），剩 11 条 | 最便宜，先把验收口径做实；GUI 那组是安全点依赖链，顺序反了白做 |
| 第 5 批（进行中） | RHI 收口：已完成并写回 covered 的有 `97` 窄呈现面、`705` 具名呈现结果、`178` 缓存只读处理器与工厂缝、`438` 公开头去 spirv-cross、`179` Slang 独立成 target（`d4299a936`/`d9795e75e`/`c937baefe`/`603a6eecf`/`5546603ea`）；`779`/`781` 动态 UBO 与每模型 arena 已落地并写回，`704` 已 covered。剩余 `165` 的离线预编译与发布模式开关、`103` 的纯创建入口收窄 | 判据一律看二进制与具名结果，不看改了哪些名字 |
| 第 5b 批（已完成） | `781` 每模型参数 arena + `779` 设备级验收（同一笔车道）：一材质一 UBO 改成一 arena + 动态偏移。BindingProbe 双端 REPEAT/CROSS `exact=1.000000 max=0`；`DynamicUniformOffsetTest` 两端都读出红/蓝两色 | 交付与判据在同一次双端对照里闭合 |
| 第 5c 批（进行中） | GUI A 档剩余 11 条：弹层两代退休（`483`）、Dock listener 快照（`485`）、回调快照证据收口（`506`/`511`）、`detachAllChildren`（`510`）、builder setter（`504`）、文本双色槽与按钮逐状态色（`607`/`588`）、secure UITextField（`529`）、content browser tile 身份（`579`）、gizmo detach（`127`） | 窗口门禁已清零（77/77，`--fail-on-skip`），这一批可连续做 |
| 第 6 批 | 生成期烘焙 `575`/`584` 与依赖它们的 C 类 | 与 GL 线刚收的口径同一条证据链（运行时翻译 → 生成期烘焙） |
| 第 7 批 | GUI 契约：`209`/`211`/`212` 布局默认、`283`/`286` undo 所有权、`503` popup 边、`682` 清屏范围、`788`/`790`/`821` chrome 与文档反射 | 与第 4 批的 `473` 家族同一条派发/生命周期主线 |
| 第 8 批 | 资源确定性：`456`/`493`/`498` clip 播放模式与确定性捕获、`726` VFS 单一门、`565` 载入失败回滚、`805` 规范字节单一函数 | 这一批**全部单测可判**，不需要窗口或设备：适合连续做、不必等桌面 |
| 第 9 批 | 脚本线 `280`（反射驱动的脚本 API 与 Lua stub），解锁其余 17 条 | 最长的一条依赖树，放最后 |

整栈处置（2026-12-03 定）：**网络（含 HTTP）与托盘都不 drop，排最低优先级、不排期**；能力位不再单独立项，改为并入第 3 批的「tier → capability 表 + 选择入口」，理由见下。

不排期的线（保留在台账，不 drop）：

- **网络（含 HTTP）**：**改判为找回线**（2026-12-09）。基线分支上有 `Engine/Source/Framework/Network/`：`IConnection`、`NetEndpoint`、`NetBackends`、`TcpAsioConnection`、`NetFactoryNone`，GUI Host 另有 `IHttpClient`（Cocoa + fallback）。2026-11-30 的移植尝试只以未跟踪文件存在于 `ya-wt-texture`，现已保全到分支 `preserve/network-seam-20261130`（未并入 main、未构建）。开工前须先审这份移植再决定收哪一版。
- **macOS 托盘**：编辑器体验项，成本可控但不影响渲染与找回，等前四批走完再谈。

## 支线状态

| 支线 | 状态 | 证据（能力，不是提交号） | 下一步 |
| --- | --- | --- | --- |
| 相机与几何正确性 | 已落地 | 正交深度按 0..1、法线按视口比例、天空盒全屏 pass、切投影不改取景、`near_clip`、天空盒参考 FOV 跟随相机 | 无 |
| 双后端同编 | 默认已开 | 两个后端默认 true，`--render-api` 运行时选；双后端产物与单后端产物逐像素相同（各 3145728 px） | 无 |
| RHI 符号归属 | 已修 | dispatcher 收进 `ya-rhi-backends`，`libya-rhi-vulkan` 的 GL 符号 167→0，全量 2259 通过 0 失败 | 无 |
| 截图与自动化真值 | 已落地 | copy 真执行且 `waitIdle` 后才写 PNG；没拍到 `exit 1` 并报出缺哪一环；**基线可复现**：`--fixed-dt` 钉时间 + `--screenshot-strict-tick` 先等 5 项稳定（含纹理 decode）再起算帧、稳定点归零动画时钟；两端各 3/3 同一哈希 | 保持；新的截图类判据都走这条 |
| 双端验收债 | 基线上线，已无结构级 | 矩阵 3 identical / 6 数值级 / 2 单像素 / **0 结构级**；`AssetClosure` 修好后两端 `px>8=0`；双后端与单后端产物逐像素相同 | `--frame` 语义已变，任何比对前先按新配方重拍；改渲染后重拍矩阵 |
| 退出期资源与析构 | 已收口 | 延迟删除队列在 GL 按帧排空；`~AssetManager`/`~TaskQueue` 不在退出期打日志；任务池关停后提交被丢弃（显式关停 + 可平凡析构标记）；`destructor-logging` lint 只盯静态生命周期对象 | 无 |
| 索引采样契约 | 设计已定 | 一份契约 + 两种编码（非均匀索引 / 常量 switch），容量由能力位与设备上限选；GL 侧 profile 必须是生成期轴 | 第 3 批开工 |

## 串法：按「怎么验」分批，不按模块

每批只在一种证据上收尾，避免一轮里反复切换验证手段（换一次就要重启窗口/重跑对照）。

| 验收手段 | 批次 | 现状 | 能不能连续做 |
| --- | --- | --- | --- |
| 单测 + lint（无设备） | 第 8 批资源确定性、第 9 批脚本（口径定后）、工具链余项 | 已具备 | 能，一口气做完 |
| 一次双端渲染对照 | 第 5b 批（已完成）、第 6 批烘焙 | 门禁已跑通 | 能，一批一次对照 |
| 窗口化 / 桌面 | 第 5c 批 GUI A 档剩余 11 条 + 第 7 批 GUI 契约 | **窗口组 77/77，`--fail-on-skip` 已清零** | 能：窗口证据可用；新增 GUI 用例必须走 `--fail-on-skip` |
| 等外部口径 | 第 9 批脚本 `280`、托盘 59 条 | 未定 | 不能：要人定 API 面/是否做 |

## 卫生（2026-12-10 盘点）

- main 领先 origin **77** 个提交，尚未推送。
- 除 `agent/uaw2`（领先 878 / 落后 764，GUI 重写线）外，所有支线分支都已 0 领先，内容在 main 上。
- 陈旧 worktree 里还有未提交内容：`ya-wt-gl`（GL 计数器）、`ya-wt-glbake`（着色器置换烘焙）、
  `ya-wt-texture`（**整条 network seam 以未跟踪文件形式存在**，main 上没有 `Framework/Network/`）。
  这条线不在任何台账行里，且只存在于工作区 —— 属于会丢的资产，需要决定：收进仓库还是明确丢弃。

## 决定：渲染后端只支持「切换后重启」，不做运行中切换（2026-12-09）

选定一个后端基本就固定了；运行中跨后端切换要动每一类资源的维护方式，收益极小。所以：

- `set_render_api` / 编辑器下拉 = **写入下次启动使用的后端**，返回 `restart_required` 并说明后果，不假装已生效；
- **不做**帧边沿应用与暂存状态：已落地的 `AppRenderCoordinator` 帧首应用、跳帧标记、`requestAPIChange` 接线全部撤掉；
- `canSwitchRenderAPI` 那套窗口能力判定保留在 `RenderRuntime`（它是既有缝，别的地方可能用），但**不再是产品路径**；
- 「下次启动用它」必须有单一真源：写进配置文件的那一个键，启动时由唯一读取点消费；
  这就是先前判成「不要实现」的持久化设计——那条判断随本决定一起反转，`verify_backend_restart` 恢复验证持久化。

## 决定：双端差异必须在专用夹具上判，Vulkan 破了就修（2026-12-09）

- 对比不用整场景：动画、光照、渲染设置、后处理、UI 都会污染差异，判不出「参数有没有送到对的槽」。
  用 `BindingProbe` 这一族静态夹具：静态、无光照依赖（unlit 或固定光照）、3 个物体同 mesh 只差材质参数、固定机位、无 UI。
- 判据是**逐区域颜色相等性**（三块中心像素应是红/绿/蓝），不是全局 mae——「A 画成 B 的颜色」才是可读的症状。
- 顺序：夹具自证（未改动的 main 上 GL/VK 必须一致）→ 症状可复现 → 对照实验定位（关掉 dynamic offset 看是否恢复）→ 修。
  第 0 步不过就停下报基线错位，不进后面的判读。
- Vulkan 侧的问题要修，不记成缺口；`raw-RHI 手动 image 在 Vulkan 单测里不产像素` 已确认为测试路径缺口，
  由 `00db7c38b` 关闭（补 `submitFrame` 与 pipeline 的 color blend attachment）。

## 双端配方

```bash
# 默认就是两个后端同编；只有要瘦身时才写 --ya_opengl=no
./ya b ya-game-runtime
./ya shot HelloMaterial --scene Example/HelloMaterial/Content/Scenes/HelloMaterial.scene.json \
  --out /tmp/vk.png --render-api vulkan --pipeline forward
./ya shot HelloMaterial --scene Example/HelloMaterial/Content/Scenes/HelloMaterial.scene.json \
  --out /tmp/gl.png --render-api opengl --pipeline forward
```
## 决定：持久化驱动缓存按管线形状声明命名（2026-12-10）

- 781 的「动态偏移在 Vulkan 上不生效」不是绑定链路问题：`Engine/Saved/PipelineCache` 里按驱动
  `pipelineCacheUUID` 命名的 blob，把为**静态** UBO 布局编译的 pipeline 交回给了把同一 binding
  改成 `UNIFORM_BUFFER_DYNAMIC` 之后的创建请求；静态 binding 按定义没有动态偏移，于是每个 draw
  读的都是 descriptor 基址（slot 0）。删掉缓存后双端逐字节相同。
- 处置：blob 名 = 驱动 `pipelineCacheUUID` + 管线形状指纹，指纹由 `Render3D/Common/MaterialParamBindings.h`
  里的声明折叠而成（编译期随声明变化）；没有指纹就不持久化。契约见 [architect/domains/rhi.md](../architect/domains/rhi.md)
  `RHI-INV-03`。781 与 779 已落地（`351a328da`）。
- 反射里没有这个位：实测 `spirv-reflect` 对同一份 `Unlit.slang.stage4.spv` 报
  `VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER`，而同一模块配静态/动态两种 layout 是两种行为。所以「从 shader
  生成 layout」只能覆盖资源种类、编号与尺寸，寻址方式必须留在引擎侧的声明里。
- 证据口径：release / profile 构建里 Vulkan validation 是关的（有意，加载层会把 profile 数字拖成
  噪声），「没有 VUID」不构成证据；`YA_VULKAN_VALIDATION=1` 可在单次运行强制打开（`5879c1342`），
  打开后立即报出 `SceneDepth` 的 depth/stencil 屏障 VUID。
- `Engine/Saved/PipelineCache` 不再需要手工清理；反过来，任何在「pipeline 形状变更后没清缓存」时期
  拍的 Vulkan 截图都不可信，C 线矩阵要按新配方重拍。
## 决定：描述符布局与 shader 反射对账（2026-12-10）

- 路线定为「shader 作源、代码里复刻声明来验证」，也就是双写加对账：`reconcileDescriptorLayouts`
  在 Vulkan 图形与计算管线创建时运行，反射无条件执行（不再由 `ShaderReflectionConfig` 开关门控），
  不符即具名拒绝、不建管线。契约见 `architect/domains/rhi.md` `RHI-INV-04`。
- 反射单侧派生这条路已经关死：SPIR-V 不表达 static/dynamic，且现有 shader 的 set 编号并非都
  从 0 连续（`ShaderReflection::merge` 会拒绝），所以「派生 layout」从来不可能成为唯一来源。
- 证据：全量 `./ya test --target ya` 2341 例；`run_backend_parity --require-identical` 暖缓存
  双端 `exact=1.000000 max=0`；阴性对照见契约条款；冷启动 5 帧 0.92s（改前 0.89s）。

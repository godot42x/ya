# 计划决定（长期有效）

本文件只保留长期决定与验证配方；阶段状态、顺序、计数与逐行台账只在本地记录
（`AGENTS.local.md`，不随仓库推送）。

## 双端配方

```bash
# 默认就是两个后端同编；只有要瘦身时才写 --ya_opengl=no
./ya b ya-game-runtime
./ya shot HelloMaterial --scene Example/HelloMaterial/Content/Scenes/HelloMaterial.scene.json \
  --out /tmp/vk.png --render-api vulkan --pipeline forward
./ya shot HelloMaterial --scene Example/HelloMaterial/Content/Scenes/HelloMaterial.scene.json \
  --out /tmp/gl.png --render-api opengl --pipeline forward
```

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
  补了 `submitFrame` 与 pipeline 的 color blend attachment。

## 决定：持久化驱动缓存按管线形状声明命名（2026-12-10）

- 781 的「动态偏移在 Vulkan 上不生效」不是绑定链路问题：`Engine/Saved/PipelineCache` 里按驱动
  `pipelineCacheUUID` 命名的 blob，把为**静态** UBO 布局编译的 pipeline 交回给了把同一 binding
  改成 `UNIFORM_BUFFER_DYNAMIC` 之后的创建请求；静态 binding 按定义没有动态偏移，于是每个 draw
  读的都是 descriptor 基址（slot 0）。删掉缓存后双端逐字节相同。
- 处置：blob 名 = 驱动 `pipelineCacheUUID` + 管线形状指纹，指纹由 `Render3D/Common/MaterialParamBindings.h`
  里的声明折叠而成（编译期随声明变化）；没有指纹就不持久化。契约见 [architect/domains/rhi.md](../architect/domains/rhi.md)
  `RHI-INV-03`。
- 反射里没有这个位：实测 `spirv-reflect` 对同一份 `Unlit.slang.stage4.spv` 报
  `VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER`，而同一模块配静态/动态两种 layout 是两种行为。所以「从 shader
  生成 layout」只能覆盖资源种类、编号与尺寸，寻址方式必须留在引擎侧的声明里。
- 证据口径：release / profile 构建里 Vulkan validation 是关的（有意，加载层会把 profile 数字拖成
  噪声），「没有 VUID」不构成证据；`YA_VULKAN_VALIDATION=1` 可在单次运行强制打开，
  打开后立即报出 `SceneDepth` 的 depth/stencil 屏障 VUID。
- `Engine/Saved/PipelineCache` 不再需要手工清理；反过来，任何在「pipeline 形状变更后没清缓存」时期
  拍的 Vulkan 截图都不可信，C 线矩阵要按新配方重拍。

## 决定：描述符布局与 shader 反射对账（2026-12-10）

- 路线定为「shader 作源、代码里复刻声明来验证」，也就是双写加对账：`reconcileDescriptorLayouts`
  在 Vulkan 图形与计算管线创建时运行，反射无条件执行（不再由 `ShaderReflectionConfig` 开关门控），
  不符即具名拒绝、不建管线。契约见 `architect/domains/rhi.md` `RHI-INV-04`。
- 反射单侧派生这条路已经关死：SPIR-V 不表达 static/dynamic，且现有 shader 的 set 编号并非都
  从 0 连续（`ShaderReflection::merge` 会拒绝），所以「派生 layout」从来不可能成为唯一来源。
- 证据：全量 `./ya test --target ya` 通过；`run_backend_parity --require-identical` 暖缓存
  双端 `exact=1.000000 max=0`；阴性对照见契约条款。

## 提议：SSR 金属 F0（2026-12-11，未来再做）

- `RENDER-INV-03`（architect/domains/render.md）留作提议：SSR 现在统一按介电 `F0 = 0.05`
  计反射权重，金属镜面地板在 intensity 3.0 下倒影偏淡。
- 实现时从 GBuffer RT2 读 metallic，按 `F0 = lerp(0.04, albedo, metallic)` 计权，
  以 `SSRReflection` 场景 intensity 3.0 的 on/off A/B 与倒影区域占比验收。

# 业界依赖方向对照

用于评估 [system.md](../system.md) 的全局依赖条款。只用固定版本的真实源码；结论不替代本项目的验证。

## 来源

| 项目 | 版本 | commit | 取证方式 |
| --- | --- | --- | --- |
| Godot | 4.3-stable | 77dcf97d82cbfe4e4615475fa52ca03da645dbd8 | 源码 #include，按预处理条件分类 |
| Bevy | v0.15.0 | 3f2baf8ecd7f8948fb67cf11b0f2811d7a1ca1ae | 各 crate 的 Cargo.toml `[dependencies]`，由 cargo 强制 |
| Jolt Physics | v5.2.0 | a63aa3b8e24cf95f3fab2613f9a3015b164ef62c | Jolt/Renderer/DebugRenderer.h |

Unreal 未取证：官方文档站拒绝抓取，源码需要授权账号。本页不以它作判据。

## Godot 4.3-stable

Godot 没有按模块强制依赖，层次靠约定与 TOOLS_ENABLED。各方向的包含数：

| 方向 | 总数 | 无条件 | 说明 |
| --- | --- | --- | --- |
| core → scene / servers / editor / drivers | 4 | 3 | core/io/resource.cpp 包含 scene/main/node.h；resource_loader.cpp 包含 rendering_server.h；remote_debugger.cpp 包含 display_server.h |
| servers → scene / editor | 17 | 16 | 多为 scene/resources 的资源类型；唯一的 editor/ 包含在 TOOLS_ENABLED 内 |
| scene → editor | 16 | 0 | 全部在 TOOLS_ENABLED 内 |
| servers/rendering → drivers/vulkan | 0 | 0 | Vulkan 驱动只在 platform/ 创建，如 platform/macos/display_server_macos.mm |
| scene → drivers | 0 | 0 | — |
| servers/physics_* → rendering / scene | 1 | 1 | godot_soft_body_3d.cpp 包含 rendering_server.h，文件内未使用 |
| scene/main、scene/2d、scene/3d → scene/gui | 10 | 10 | viewport、window、scene_tree、tile_map 等 |
| scene/gui → scene/3d、physics | 0 | 0 | — |
| scene/gui → scene/main | 16 | — | 控件就是节点 |

后端互操作：RenderingDevice::get_driver_resource 返回不透明句柄，上层不包含驱动头。
软体渲染：物理服务器通过 PhysicsServer3DRenderingServerHandler 把顶点数据交给渲染侧。

## Bevy v0.15.0

下表为各 crate 的引擎内依赖，省略宏 crate。

| crate | 依赖 |
| --- | --- |
| bevy_utils | 无引擎依赖 |
| bevy_reflect | bevy_ptr、bevy_utils |
| bevy_ecs | bevy_ptr、bevy_reflect（可选）、bevy_tasks、bevy_utils |
| bevy_app | bevy_derive、bevy_ecs、bevy_reflect、bevy_tasks、bevy_utils |
| bevy_asset | bevy_app、bevy_ecs、bevy_reflect、bevy_tasks、bevy_utils |
| bevy_hierarchy | bevy_app、bevy_core、bevy_ecs、bevy_reflect、bevy_utils |
| bevy_transform | bevy_app、bevy_ecs、bevy_hierarchy、bevy_math、bevy_reflect（均可选） |
| bevy_render | bevy_app、bevy_asset、bevy_ecs、bevy_hierarchy、bevy_image、bevy_mesh、bevy_transform、bevy_window 等；外部 wgpu、naga |
| bevy_ui | bevy_render、bevy_sprite、bevy_text、bevy_core_pipeline、bevy_ecs、bevy_transform、bevy_window 等；不含 bevy_pbr |
| bevy_gizmos | bevy_render、bevy_pbr、bevy_sprite、bevy_core_pipeline（均可选） |
| bevy_scene | bevy_asset、bevy_ecs、bevy_hierarchy、bevy_transform、bevy_render（可选） |

抽象层是外部库 wgpu，引擎没有自建 RHI 与后端分层，因此不用于对照 SYS-DEP-03。

## Jolt Physics v5.2.0

DebugRenderer 只包含 Jolt 自身的 Core、Math、Geometry 头文件。
DrawLine、DrawTriangle、CreateTriangleBatch、DrawGeometry、DrawText3D 均为纯虚函数，由宿主引擎实现。
是否编译调试绘制由 JPH_DEBUG_RENDERER 控制（Jolt.cmake）。

## 逐条结论

| 条款 | 业界对照 | 本次调整 |
| --- | --- | --- |
| SYS-DEP-01 | Godot 用 TOOLS_ENABLED 隔离，Bevy 用 crate 隔离 | 写明不设条件编译的例外 |
| SYS-DEP-02 | Bevy 支持；Godot core/ 是反例 | 补上“不包含其他域头文件” |
| SYS-DEP-03 | Godot 支持；Bevy 不同构 | 增加后端只在应用层选择、互操作走不透明句柄 |
| SYS-DEP-04 | Bevy 支持，但 bevy_asset 依赖 bevy_app | 放宽到可依赖 APP 的纯接口；收紧为只有 GPU 资源运行时依赖 RHI |
| SYS-DEP-05 | Bevy 支持；Godot 相反 | 保留，理由改为 GUI 独立产品线 |
| SYS-DEP-06 | 无先例；只有“不依赖 3D”一项一致 | 明确可依赖 ya-render-resources 与 ya-render-2d，标为产品决定 |
| SYS-DEP-07 | Jolt 的注入接口是直接先例 | 写明接口由 PHYS 定义、由上层实现 |

## 复现

```bash
git clone --depth 1 --branch 4.3-stable --filter=blob:none --sparse https://github.com/godotengine/godot.git
git clone --depth 1 --branch v0.15.0 --filter=blob:none --no-checkout https://github.com/bevyengine/bevy.git
git clone --depth 1 --branch v5.2.0 --filter=blob:none --no-checkout https://github.com/jrouwe/JoltPhysics.git
```

Godot 的计数对每处 #include 记录它所在的预处理条件栈，头文件守卫不算作条件。

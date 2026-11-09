# 后端切换契约（Vulkan ⇄ OpenGL）

结论先说：**切换 = 记录请求 + 下次启动生效**，不存在原地热切换。这条约束是设计出来的，
不是暂未实现；任何"面板里点一下立刻换后端"的需求都要改成"重启后换"。

## 一次切换的完整路径

1. 调用方（UI、自动化 RPC、测试脚本）请求目标后端；
2. `RenderRuntime::requestAPIChange(target)` 判定：
   - `None` = 取消挂起的请求；
   - `target` 等于**当前正在跑**的后端 = 也当作取消（"我不想改了"）；
   - `IRender::isRenderAPIAvailable(target)` 为假 = 拒绝，并留下人类可读的
     `_backendChangeReason`（按"本构建能不能造出这个后端"判断，不用枚举白名单，
     白名单会和工厂漂移）；
   - 否则记下 `_requestedRenderAPI`，**当前设备、管线、GPU 资源全部照旧运行**；
3. 宿主持久化：`AppRenderServices::requestRenderAPIChange` 调
   `render_api_settings::storeRequested`。持久化放在应用层，因为框架不拥有"设置存哪"
   —— 那个值只对下一次启动有意义；
4. 下次启动：`AppLifecycle` 决定后端。`YA_RHI` 环境变量**优先级最高**（脚本要能钉死后端
   而不碰存储），否则 `render_api_settings::requestedOr(默认)`，并打一行
   `Using <API> RHI (persisted backend request)`；
5. 存储值本身不可用（旧版本残留、别的平台写的）时**只警告不失败**：
   `stored backend '<x>' is unusable here; using <default>`。

存储位置：配置文件文档 `runtime` 的键 `render.apiRequested`，值走
`ERenderAPI::getName`（解析时兼容 `gl`/`vk`/`OpenGL`/`vulkan` 等写法）。
本机文件是 `Engine/Saved/Config/Runtime.json`，和其它渲染设置同文档，不另起一套存储。

## 为什么不是原地热切换

- macOS 上 GL 的 context 属于**窗口**，换后端要先换窗口，而窗口重建会把宿主、输入法、
  docking 布局一起带走；
- 设备对象下面的东西都要在**另一个设备**上重建：管线、字体图集、per-flight 缓冲、
  纹理缓存、阴影图集，任何一步失败都没有"回滚到原后端"的干净状态；
- 因此"失败保护"这件事从"热切换时回滚"变成"请求阶段就判定可用性 + 下次启动决定"，
  失败的代价被压到一次启动，而不是一次运行。

## 怎么验证

`uv run --python 3.12 python Engine/Test/Integration/render/verify_backend_restart.py --out <dir>`：

| 用例 | 存储值 | 期望 |
| --- | --- | --- |
| opengl-requested | `OpenGL` | 起来是 OpenGL |
| vulkan-requested | `Vulkan` | 起来是 Vulkan |
| impossible-request | `direct3d12` | 警告 + 回落到默认 |
| nothing-requested | 无 | 默认 |

脚本会**清掉 `YA_RHI`** 再启动，所以"起来是 GL"只能来自持久化请求；判定依据是后端自己
打印的 banner（GL 是 `OpenGLRender: <renderer> | GL <version>`，Vulkan 是
`Vulkan instance created successfully`）加"另一个后端 banner 不出现"。脚本用完还原配置。

**没有自动化保证的部分**：真实用户改设置面板 → 重启的路径没有端到端测试（面板点击本身
没有被驱动），只验到"存储值决定启动后端"这一层。

## 两个后端渲染同一帧怎么验

`uv run --python 3.12 python Engine/Test/Integration/render/run_backend_parity.py --out <dir> [--pipeline forward]
[--point-shadows --point-indirect off] [--project P --scene S]`：同一场景、同一固定相机、
每后端采集两次，报告 exact / ±1 / MAE / max。默认场景会把相机钉到历史姿势；`--scene` 指定的
场景保留自己的相机。GL 没有 indirect draw，所以点光阴影在 GL 上走直连路径
（`--point-indirect off` 让两个后端都走直连，比较才有意义）。

当前数字与未闭合项（例如某个场景里点光阴影还剩一小块差异）以
`.agent/plan/opengl-backend/plan.md` 的 GL-02 为准，不在这里复制一份会腐的表格。

## 常见坑

- **`YA_RHI` 优先级高于持久化**：脚本里忘了 unset，就会得到"看起来切换没生效"的假象；
- **请求等于当前后端 = 取消**：不要用"请求当前后端"来表达"确保是它"，
  那会清掉挂起的请求；
- **存储值不做迁移**：改名的后端会在旧配置上触发一次"unusable"警告后回落，
  这是有意为之——一个过期的请求不该让启动失去设备；
- **切换的代价是重启**：任何"必须立即生效"的自动化流程都应该用 `YA_RHI` 分两次跑，
  而不是在一次进程里换后端。

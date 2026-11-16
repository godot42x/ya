# 命令录制与 flush 粒度（历史实验）

以下策略、符号和数字记录历史版本的实验，不代表当前仍有同名 CommandStream、flush 开关或 GL 后端。使用结论前，从 `RuntimeRenderContext`、`RenderDeviceState`、`RHI/Core/CommandBuffer.h` 和 Vulkan 实现重新追踪；生命周期见 [resource-lifetime](resource-lifetime.md)。


渲染命令**只有一种实现**：每条命令以 32 字节步长写进 `CommandStream`，后端在 flush 时按顺序注入。
所谓"录制模式 / 立即模式"不是两套代码，而是**什么时候把流注入**，由 `CommandBuffer::setFlushPolicy`
选择（或环境变量 `YA_CMDBUF_FLUSH`，所以对比不需要重编）。

| policy | 注入点 | 复现的是什么 |
| --- | --- | --- |
| `PerFrame`（默认） | `executeAll()`、`end()`、`generateMipmaps()` | 每帧一次注入 |
| `PerPass` | 上述加每次 `endRendering()` | 状态变更按 pass 批量落地 |
| `PerCommand` | 上述加每条命令之后 | 经典立即式后端 |

三种策略下**命令数组逐字节相同**，所以"改了什么"可以用表格回答而不是靠论证：后端只实现
`ICommandSink::apply*`，每次 flush 恰好一次虚调用。

## 等价性：粒度只改变"何时"，不改变"什么"

| 检查 | `PerFrame` | `PerPass` | `PerCommand` |
| --- | --- | --- | --- |
| GL RHI 套件（`ya-rhi-gl-windowed-test`） | 16/16 | 16/16 | 16/16 |
| 窗口化扫描（`ya-windowed-test`） | 32/32 | 32/32 | 32/32 |
| deferred 采集跨后端 exact RGBA | 0.996047 | 0.996047 | 0.996047 |
| 同后端重复采集 | 1.000000 | 1.000000 | 1.000000 |

复现：对同一场景依次设 `YA_CMDBUF_FLUSH=frame|pass|command` 跑
`Engine/Test/Integration/render/run_backend_parity.py --pipeline deferred`，比较三次报告。

## 成本（分母写清楚）

录制一条命令（其余成本的地板），100k 条、每条 32 B：**2.1–2.4 ns/命令**。

加上"把流重放进 sink"的注入成本（同一批 100k 命令；假 sink 每次调用还会拼一个字符串，所以这些是
框架成本的**上界**）：`PerFrame` 14.1–14.5、`PerPass` 9.8、`PerCommand` 11.8–12.3 ns/命令。这几个
数字**排不出名次**（第一轮还要付分配器与缓存预热），它们的作用是抓住"flush 重新进入录制器"或
"每条命令都走一遍 side table"这类退化。

端到端同一固定相机场景 490 帧的 wall/user 同样分不出粒度：`PerFrame` 41.2/19.3、`PerPass`
37.5/14.9、`PerCommand` 37.0/14.4、`PerFrame` 热重复 38.1/16.9 —— 热重复插在中间，说明那是
**运行顺序**而不是策略差异。一帧只记录几千条命令，`PerCommand` 的框架成本在微秒级。

## 默认为什么仍是 per frame

没有任何测量支持切换：画面逐位相同、帧时间差异是噪声、而"每帧一个注入边界"是需要推理的边界里
最少的那个。`PerPass` 留给 flush 会真正提交的 sink，`PerCommand` 仍是二分渲染差异时诚实复现
"立即式"语义的手段。

## 这次重构换来了什么

- **每次 flush 一次虚调用，而不是每条命令一次。** 面向 pass 的类型没有虚函数；唯一的运行时多态
  是 `ICommandSink::execute`。
- **录制期零分配。** 旧路径把每条命令装进 `std::variant`，每次 descriptor bind 与 push constant
  都复制一个 `std::vector`。
- **不再有两套声明。** 旧的宏把接口类一分为二，于是每个后端各声明并实现一遍命令集；漂移就是这样
  发生的：`SetDepthBias`、debug label、真正的 `transitionImageLayout` 签名都丢过，GL 分发器还
  漏掉了 `BeginRendering` / `EndRendering`。

两个只有"到处都跑录制路径"才会暴露的缺陷，现在都有测试钉住：payload union 的标量覆盖了记录的
指针（每个记录下来的指针都被破坏，第一次 `dynamic_cast` 就崩），以及 Vulkan 的隔离命令缓冲
`end()` + submit 了原生缓冲却没注入，导致所有上传被丢弃。

## 想要更高分辨率的帧时间

用 `--benchmark` 走 `bench_summary.json`，而不是 wall clock。上面的结论不依赖它。

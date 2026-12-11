# 直接读中间目标（AOV）做量化排查

判据是"这个 pass 到底输出了什么值"，而不是"最终画面看起来对不对"。最终画面经过
合成、色调映射、UI 与编码，AO 弱了、被后面的 pass 吃掉、还是根本没算，三种情况看起来一样。

## 何时用

- 疑点在某个中间结果：SSAO/AO、depth、bloom、shadow map、albedo/normal
- 已经有"看起来不对"的截图，但说不清是值错了还是被覆盖了
- 需要给出数字（均值、占比、分位）而不是形容词

## 读法

`capture_render_target`（`caa1450ae`）直接拷目标到 PNG，不经视口、不经色调映射：

```bash
./ya control call --project HelloMaterial --method capture_render_target \
    '{"name":"SSAO","path":"/tmp/ao.png"}'
```

- 名字取 debug 目录的槽位标签，大小写不敏感；写错时返回全部可用名字，省掉猜名字的往返
- 目标只在有请求的帧发布，所以实现里延后两帧再取，不是当场读一张还没生成的图
- 输出是**目标自身分辨率**，不是视口分辨率；两者像素坐标不要混用
- 8 位化按格式语义：unorm/float 读成 0..1；**深度目标退化后没有信息**（实测 D32 全落在 251–255），
  要读深度需要先加 16 位输出

## 配套控制

- `set_editor_camera {"position":[...],"rotation":[...]}`：rotation→dir 换算
  `dir = (cos(p)·sin(yaw), sin(p), −cos(p)·cos(yaw))`，`p = rotation.x`，`yaw = −rotation.y`
- `set_render_setting {"key":"render.deferred.ssao.radius","value":5}`：写 runtime 配置并**重载管线**
  （stages 只在 init 读参数，不重载等于没改）；改完等 reload 结束再取图
- 一次只改一个量；改完把原值写回——共享的 `Engine/Saved/Config/Runtime.json` 不是私有文件

## 单变量实验

1. 先取一组基线，让"随什么变化"变成数字（例：同位置三个俯角的 SSAO 均值）
2. 对每个候选因子各关一次：半径、偏置、判据项（判据项要改 shader → 重建 → 复测）
3. 判据优先用**占比**而不是均值：均值 0.999 与 0.931 都贴着 1，占比 0% 与 23.8% 才分得开
4. 必须有控制项：挑一个确定会改变结果的开关各测一次；指标不动说明指标不测它声称的东西

工作示例（SSAO 掠射角失效）与三个判别实验的实际数字见
[plan/ssao-occlusion-quality.md](../../../plan/ssao-occlusion-quality.md)。

## 坑

- **截屏不是目标值**：早期用截屏 + 像素统计排查 AO，结论反复，原因就是合成与色调映射都在中间。
  能直接读目标就不要再用截图反推。
- **8 位深度无信息**：不要拿它判断"深度对不对"。
- **参数拉满会二值化**：UI 上限（radius/bias/power/intensity 全高）时任何小块遮挡都被放大成纯黑，
  容易把"参数极端"误读成"算法坏了"。先核对参数与其默认值。
- **自己的实例持有 checkout lease**：`./ya run-editor` 活着的期间 `./ya b` 会静默等待十几分钟，
  看起来像构建卡死（详见 `ya-build`）。只停自己拥有的实例，不按进程名 `pkill`。

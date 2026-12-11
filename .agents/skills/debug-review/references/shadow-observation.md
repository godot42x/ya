# 阴影观测：先建能判红的环境，再谈原因

这份文档只讲怎么**观测**，不讲怎么修。规则一条：没有先建出可稳定判红/判绿的环境之前，任何“我猜是 X”都无效。

## 为什么截图不能当判据

`--screenshot` 的回读没有等 GPU 完成。实测同一配置连跑 5 次：

| 运行 | 1 | 2 | 3 | 4 | 5 |
|---|---|---|---|---|---|
| mean | 0.0 | 0.0 | 0.0 | 0.0 | 87.22 |

4 次全黑 1 次正常。更糟的是对照组：`directionalEnabled: false` 有时输出与开启时**逐位相同**。所以截图既不能证明“有”，也不能证明“没有”。

可用的观测是每帧等 GPU 的录制链路（`./ya sequence record`）和渲染图 trace。

## 三个开关，一个总闸

`ShadowSettings::isEnabled()` 的实现是 `quality != EShadowQuality::Off`：

```cpp
// Engine/Source/Framework/Render/Render3D/0_include/Render3D/Common/ShadowSettings.h:82
[[nodiscard]] bool isEnabled() const { return quality != EShadowQuality::Off; }
```

**它不看 `directionalEnabled`。** 实测同一场景、同一构建，只改 `quality`：

| quality | Directional Shadow Cascade pass 数 |
|---|---|
| 0 (Off) | **0** |
| 1 (Low) | 40 |
| 2 (Medium) | 40 |
| 3 (High) | 40 |
| 4 (Ultra) | 40 |

所以调 `distance`、`cascades`、`resolution` 之前，先确认 `quality != 0`，否则所有调参都是在关掉的系统上做实验。

第二个陷阱：`applyQualityPreset` 会**覆盖** `directionalEnabled`、`directionalCascades`、`resolution` 等字段。`applyAutomationOverrides` 里 quality 排第一，后面的字段再覆盖它，顺序是对的；但配置文件里如果只写 `quality` 不写其它，就会拿到该档位的预设值。

第三个陷阱：`directionalEnabled: false` 只跳过**绘制**，light pass 仍绑定 `BasicShadowMap.Directional` 采样。关掉后读的是过期内容。

## 判据：渲染图 trace

```bash
./ya run HelloMaterial -- --scene <scene> --automation-config <cfg> \
  --exit-after-frame 60 --no-focus --log-level info --render-graph-trace > run.log 2>&1
./ya shadow trace --log run.log
```

退出码 0 = 存在 cascade pass 且都在 light 之前；1 = 没有 cascade，或顺序反了；2 = 用法错误。

输出会直接说出是哪种情况：

```
shadow trace: cascades [0, 1] all precede the light pass in 4 dumps
  dumps=8 dependencies=[0, 31, 0, 31] issues=[0, 0, 0, 0]
  dump[1] passes=21 cascades=[0, 1] light=8 shadowAt=[1, 3, 5, 6, 7]
```

没有 cascade 时：

```
shadow trace: 8 graph dumps, none with a Directional Shadow Cascade pass.
The shadow stage built no work: check quality (Off removes every cascade
regardless of directionalEnabled), then directionalEnabled, then the light.
```

编辑器同样可用（`./ya run-editor`），trace 会多一个 `dumps` 条目，判据一致。

## 配置必须钉住

`Engine/Saved/Config/Runtime.json` 会被外部反复改写（排查期间它被改过三次：cascades 4→1→2、resolution 1024→711→1024、distance 50→500→477）。任何对照都必须用 `--automation-config` 钉住，并读日志里的 `automation overrides taken:` 行确认生效。

## 尺度检查

方向光阴影可见性由 texel 尺寸决定：

```
texel = 2 * orthoHalf / resolution
级联数为 1 时 orthoHalf = directionalDistance
```

| distance | cascades | resolution | texel | 阴影像素（相对关闭） |
|---|---|---|---|---|
| 500 | 1 | 711 | 1.406 m | **0** |
| 500 | 1 | 1024 | 0.977 m | 1865 |
| 500 | 2 | 1024 | 0.293 m | 23163 |
| 500 | 1 | 4096 | 0.244 m | 8875 |

texel 大于投影物时阴影必然消失。这不是 bug，是尺度问题。

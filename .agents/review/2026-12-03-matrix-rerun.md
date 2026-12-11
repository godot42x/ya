# 双后端矩阵重拍（稳定基线后）

2026-12-03。基线机制收口后重拍：`ya shot --frame 20` 现在表示「场景稳定后第 20 帧」，
稳定判据含 5 项（skybox / envLighting / mesh / terrain / texture decode），动画时钟在稳定点归零。
20 次出图（10 场景 × 2 端）全部 exit 0。

## 结果（Vulkan vs OpenGL，同场景同帧）

| 场景 | identical | mean% | peak | px>8 | 归类 |
| --- | --- | --- | --- | --- | --- |
| ShadowCornerProbe | **yes** | 0 | 0 | 0 | 相同 |
| SurfaceSidedness | **yes** | 0 | 0 | 0 | 相同 |
| SurfaceState | **yes** | 0 | 0 | 0 | 相同 |
| ShadowCascadeProbe | no | 0.000 | 1 | 0 | 数值级 |
| ShadowCascadeProbeFar | no | 0.000 | 1 | 0 | 数值级 |
| ShadowSnap | no | 0.000 | 1 | 0 | 数值级 |
| HelloMaterial | no | 0.033 | 8 | 0 | 数值级（边界 8） |
| ShadowCascadeHigh | no | 0.000 | 186 | 1 | 单像素离群 |
| ShadowCascadeFarther | no | 0.000 | 186 | 2 | 单像素离群 |
| AssetClosure | no | 0.226 | 51 | 137584 | **结构级** |

## 读法

- **3 个场景逐像素相同**：这是基线可信的直接证据——同一份内容在两条后端上产生同一张图。
- **5 个数值级**：peak ≤ 8，差异像素数为 0（全部落在容差内），是浮点/滤波的末位差，不是缺陷。
- **2 个单像素离群**：`ShadowCascadeHigh/Farther` 的 peak 186 但只有 1~2 个像素——级联阴影边界的单点精度差，
  不是结构差异。要注意的是这两个场景的 mean 是 0.000%，用整帧均值看会被完全掩盖。
- **1 个结构级**：`AssetClosure` 137584 像素、mean 0.226%、peak 51。此前已定性为两个诊断三角形的**填充色差异**
  （Vulkan 系统性偏亮），天空/水面/山逐像素相同。这条仍是待处理项，不是基线的锅。

## 基线口径（可复跑）

```bash
./ya shot HelloMaterial --scene Example/HelloMaterial/Content/Scenes/<scene>.scene.json \
  --out /tmp/x.png --render-api {vulkan,opengl} --pipeline forward --frame 20
```

同一命令连跑三次出同一张图（Vulkan / OpenGL 各验过 3/3）。任何旧图（含本日更早的截图）都不再可比：
帧语义从「第 N 帧」变成「稳定后第 N 帧」。
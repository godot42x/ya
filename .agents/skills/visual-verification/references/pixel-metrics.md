# 像素指标的固定基线

方法（通道、抽帧、A/B、质心）在 `../SKILL.md`。这里只放**固定基线**：场景、机位、口径、命令。
基线的作用是让两次测量可比；换场景、换机位、换帧数，数字就不再可比，也不要拿来下结论。

## 先让指标能证伪

同一指标要求在"坏的那一版"上跑出明显数字，再拿"修好的版本"去比。如果在坏版本上也接近零，
它就没有诊断力，换一个——不要用它宣布"已修好"。

## IBL / environment lighting 视觉回归

```text
scene   = Example/HelloMaterial/Content/Scenes/HelloMaterial.scene.json
target  = PBR_Sphere_5_0
camera  = pos(12,12,10) rot(-9,-39,0)
signal  = 球体表面是否能看到天空盒/环境倒影
```

- 不要把 `Cube_2_0` 这类 Phong 物体当主观察点：Phong 不采环境反射，看不出 IBL 对不对。
- 窗口与布局都要固定，否则视口尺寸会漂，逐像素对比没有意义。用空目录作为
  `--layout-overrides`，走出发厂 `Level.json` 而不是本机 `Workspace.json` 的自定义分割；
  出厂布局下视口是 570×370。

```bash
mkdir -p /tmp/ya-ibl-layout-empty
./ya run-editor Example/HelloMaterial/HelloMaterial.yaproject -- \
    --exit-after-frame=1500 --screenshot-frame=1500 \
    --screenshot=/tmp/ibl-check.png --screenshot-target=editor \
    --width=1024 --height=768 \
    --layout-overrides=/tmp/ya-ibl-layout-empty \
    --editor-camera-pos=12,12,10 --editor-camera-rot=-9,-39,0 \
    --log-level=warn --log-detail-level=error
```

- 引擎参数必须写在 `--` 之后（launcher 用 `argparse.REMAINDER` 透传）。
- `--screenshot-target=editor` 不是合法取值，解析会忽略并落到默认 viewport；不要改成 presentation。
- `--exit-after-frame=N` **不会**把截图自动推迟到第 N 帧；要晚帧抓图必须同时给 `--screenshot-frame=N`。

### 帧数规则

对 environment preprocess / offscreen resolve / 异步资源完成有依赖的问题，短帧 smoke 不算验证通过：
要跑到确实完成环境预处理的帧数再下结论。

## 被写区域（alpha 覆盖率）

"图尺寸对、图里面只写了一块"是一类独立的 bug，尺寸断言和 parity 断言都抓不到（两边同样错）。

- `capture_screenshot(target="viewport")` 抓到的是 View 的显示图（postprocess / Display 图）。
  它的 **alpha 通道能区分"没有被写过"的区域**（`alpha=0`）。
- 量法：转灰度 + 取 alpha，找出内容/不透明边界，得到"实际被写区域"，再和候选尺寸对齐——
  View extent、面板设备像素（逻辑尺寸 × density）、`InitDesc` seed、render resolution。
  对上了哪一个，就知道是谁的尺寸在冒充 render area。
- 判定口径：内容边界必须到达最后一列/最后一行（例如 1641×908 的图应覆盖 cols 0..1640、
  rows 0..904）。覆盖率不足即失败。
- 不要只靠肉眼看截图或预览器：透明/未写区域在预览器里会被渲染成白色，暗内容会被当成黑背景，
  容易把"左半幅"读成"右半幅"。
- 记录口径时同时写下图尺寸、面板逻辑尺寸、density 与帧号，否则下一次无法复现。

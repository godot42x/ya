---
title: 管线级 RT spec 的 extent 只是 init seed
triggers: GBuffer 的 renderArea 取创建期 seed（`_gBufferRTSpec.extent`）而非 View 自己的 extent → 世界只画进左上角一块（编辑器 viewport 最明显）；含"用 View 图 alpha 通道量出实际被写区域"的定位法，以及 parity/既有不变量都抓不到这类 bug 的原因
domain: render
---

# 管线级 RT spec 的 extent 只是 init seed

## 症状

编辑器 Viewport 面板只有左上角一块在渲染（其余黑），独立运行时同样把世界画进左上角。
面板尺寸、密度、既有不变量检查全都正常，没有报错。

## 症状的量化（可复用）

- `capture_screenshot(target="viewport")` 抓到的是 View 的显示图（postprocess / Display 图）。
  **PNG 的 alpha 通道能区分"没有被写过"的区域**：本次图是 1641x908，内容/不透明边界在 x=1023、
  y=767，即实际被写区域只有 **1024x768**，其余 `alpha=0`（从未写过）。
- 数字对上才知道该查谁：1024x768 = `InitDesc` 的 seed（见"根因"），1641x908 = 面板设备像素
  （821x454 逻辑 x density 2）。
- **不要只靠看图或截图预览**判断边界：透明/未写区域在预览器里会被渲染成白色，暗内容会被当成黑背景，
  必须量 alpha 或亮度边界，否则会把"左半幅"读成"右半幅"。

## 根因

`DeferredRenderPipeline::buildGBufferPass` 把 GBuffer 的 raster `renderArea` 取自
`_gBufferRTSpec.extent` —— 而那是**创建期 seed**：

- `RenderPipelineController::initActivePipeline()` 的注释已经写明：那是 init seed，之后不 resize，
  "每个 View 的资源按该 View 自己的声明 sizing"。seed 来自 `InitDesc.viewWidth/viewHeight`。
- 每个 View 的 attachment 在 `buildCreateAttachmentTexturesPass` 里用 `viewExtent`
  （= `task.output.extent`）覆盖 seed，所以 **target 是 View 尺寸、renderArea 是 seed 尺寸**：
  世界只画进 seed 那一块，GBuffer 之后的 light / skybox / sprite2D / overlay / finalize 全部继承它。
- Forward 侧是正确参照：把 `_viewRTSpec` 拷贝成局部 `viewRTSpec`，用 `stageCtx.viewExtent` 覆盖
  `extent` 之后才交给 graph。Deferred 只有 GBuffer 漏了这一层。

## 规则

帧录制期任何 render area / viewport / scissor **只能来自 View 自己的 extent**
（`task.output.extent` / `common.viewExtent` / `stageCtx.viewExtent`），不得来自
`_viewRTSpec` / `_gBufferRTSpec` / `InitDesc` 的尺寸。那两个是创建期占位；编辑器面板是设备像素、
尺寸随 dock 变化，必然与它不同。

尚未收口的相邻项：

- `appendRenderTargetEntries` 仍用 seed 向 `RenderTargetCatalog` 报告 Deferred GBuffer / View 条目。
  那是**静态描述**（每个 RT flavor 一条），不是 render area，暂时保留。
- 编辑器 smoke 的 FAILURE_MARKS `is not the panel device size` 只覆盖"图尺寸 != 面板设备尺寸"，
  **覆盖不到本类**（图尺寸正确、图里面只写了一块）。想自动守住这个 bug，需要断言 viewport 图的
  *被写区域*覆盖整幅（例如最小覆盖率下限）。

## 定位手法（下次直接用）

1. `get_world_view_state` 拿 `render_resolution` 与 `rendered_viewport_extent`；
2. `capture_screenshot(target="viewport")` 并量 alpha / 亮度边界，得到"实际被写区域"；
3. 把该区域与候选尺寸（View extent、面板设备尺寸、init seed、render resolution）对齐，确认是谁的尺寸；
4. 临时探针（改完即撤）在 pass 构建处打印 `renderArea`、执行处打印
   `rasterParams.getRenderExtent()`、finalize 处打印输入/输出纹理尺寸 —— 本次正是靠它把嫌疑从
   finalize 缩到 GBuffer（finalize 的 input/output/renderExtent 三者都是对的）。

## 验收

编辑器 viewport 图的内容边界要到达最后一列/最后一行（本次修好后：cols 0..1640 of 1641、
rows 0..904 of 908）。注意 parity 脚本是 **pass-through 断言**（viewport md5 == presentation md5），
它抓不到这类 bug —— 两边同样错；它的 md5 指纹会随内容变化，不要把它当基线。

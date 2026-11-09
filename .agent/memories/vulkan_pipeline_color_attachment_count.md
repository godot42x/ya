---
title: 管线描述里「颜色目标」被写了两遍：blend 附件数必须跟着目标数
triggers: 管线描述把颜色目标写了两遍（`colorAttachmentFormats` vs `colorBlendState.attachments`）→ 06055；补了数量又撞 00605（没请求 `independentBlend`，各目标必须逐项相同）；修法 `withColorTargetCount` 派生 + 建管线断言，GL 对这两类不一致是宽容的
domain: render
---

# 管线描述里「颜色目标」被写了两遍：blend 附件数必须跟着目标数

## 症状

HelloMaterial 纯 runtime 启动时，20 条重复校验错误，全部指向 PBRForward/PhongLit 的**不透明** forward 集合：
```
VUID-VkGraphicsPipelineCreateInfo-renderPass-06055
pCreateInfos[0].pNext<VkPipelineRenderingCreateInfo>.colorAttachmentCount (2)
  is different from pCreateInfos[0].pColorBlendState->attachmentCount (1)
```

## 根因（两个来源分叉）

`GraphicsPipelineCreateInfo` 把颜色目标写了**两遍**：
- `pipelineRenderingInfo.colorAttachmentFormats`：这个 pass 渲染进哪些目标；
- `colorBlendState.attachments`：每个目标能不能写/怎么混合。

`d302d2ad1`（[render3d/forward] give the opaque pass a real world normal）把不透明 pass 变成**两个目标**
（颜色 + 世界法线，给 SSR 读），动了 `ForwardFrameGraphPasses` 的 attachments、shader 的 `SV_Target1`、
`ForwardRenderPipeline` 的格式刷新——**没动 blend 附件**。于是格式列表 2 项、blend 1 项。
Deferred 那边更隐蔽：它给 `ForwardLitPasses::init` 传的是 `{_viewColorFormat, _viewColorFormat}`（两个占位格式，
因为不透明集合「declares two targets」），同一次 init 里 blend 只写一项 → 建管线即报 VUID。

GL 后端只会读 `attachments`（`glEnablei` 用 `attachment.index`），所以**一直画得对**，只有 Vulkan 校验在喊。

## 修法（一处算术）

`Render3D/Material/MaterialPipelines.h`：`withColorTargetCount(ci, targetCount)` —— 目标数为准重写 blend 列表；
`createSurfacePipelines` / `createTransparentPipelines` 两个 funnel 用它，`ForwardLitPasses` 与
`ForwardViewAuxPasses` 的格式刷新（`updateDesc` 绕过 funnel）也用它；`VulkanPipeline` 里加断言，
以后任何一个作者忘了就当场炸，而不是等 driver 报 VUID。

## 第二个 VUID：00605（independentBlend 没开）

补上数量后立刻冒出 `VUID-VkPipelineColorBlendStateCreateInfo-pAttachments-00605`：
「pAttachments[1] is different than pAttachments[0] and independentBlend feature was not enabled」。
本仓库**从未请求过 `independentBlend`**（grep 零命中），所以所有目标的 blend 状态必须**逐项相同**。
因此派生时不是「补一个默认 no-blend」，而是**复制第 0 项**——这也正是 GL 后端在 uniform 集合下的行为，两个后端画的东西才一致。
要让法线目标「绝不混合」得先请求 `independentBlend`（或让不透明集合关掉混合），那是另一个决策。

## 判据

- 加/删颜色目标时，**同时**改 `colorAttachmentFormats` 与 blend 列表；能派生就别手写两遍。
- 建管线报 06055 → 数量不一致；00605 → 内容不一致（或没开 independentBlend）。
- 只用 GL 验证管线改动是**不够的**：GL 对这两类不一致是宽容的。

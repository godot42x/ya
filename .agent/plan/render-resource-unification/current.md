# resource-unify 当前状态

更新：2026-11-29

## 现在做到哪

- 资源只剩 `ImageResource`：`RenderTexture` 类型与其 76 个使用点全部消失，创建走 `createImageResource`（desc 或 `ImageResourceCreateInfo`）、包装走 `wrapImageResource`；`adoptImageResource` 因退化为赋值而删除。
- 声明改名 `RenderTargetSpec`（`RenderTargetCreateInfo` 为 0）。
- `Texture` 已收敛为采样视图（分支 `recovery/texture-view`，待落地）：只剩 `_label` / `_samplerCategory` / `resource` / `retainedResources`，尺寸与格式派生自 `ImageResource`；创建与上传拆成 RHI 动词 `createUploadedImageResource` / `uploadImageResource` / `uploadCubeMapImageResource` / `writeImageRegion(s)`，`makeTextureImageResourceDesc` / `makeCubeMapImageResourceDesc` 是 usage 与 mip 级数的唯一出处；16 处创建点与 11 处包装点迁完，`Texture::wrap` 删除。
- lint 行 `render-resource-vocabulary` 现在判三条（旧名 `RenderTexture`、`Texture` 的存储创建工厂、`createImage` 的创建主人），自检逐条验证“造引用必红、删除必绿”。
- 两套配置全量、windowed、present 全绿；present 帧断言逐字节不变（corner `(26,51,77,255)`、centre `(255,64,0,255)`、coverage `0.3175`、uniqueColors `2`）。

## 还剩什么

- `ShadowMapResources.cpp` 仍直接用 `createImage` 建每级联阴影贴图（lint 的 `STORAGE_LEGACY` 里唯一一条），迁到 `createImageResource` 后可整条删掉。

## 限制

- lint 只扫 `Engine/Source`；`.agent` 下的历史文档（含 archive 与 memories）不改，它们记录的是当时的名字。
- `Texture` 不再携带通道数与源文件路径：显存估算按 `AssetTextureManager` 条目上的通道数计算，外部登记（非本管理器导入）的纹理固定按 4 通道计。

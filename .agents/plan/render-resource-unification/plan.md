# 渲染资源口径统一（ImageResource）

## 目标

上层与 RHI 对“图像资源”只保留一个对象概念，按契约 RENDER-AUTH-02 执行：

- 资源：`ImageResource`（唯一有身份、寿命与句柄的类型）；
- 声明：`RenderTargetSpec`（一组附件与 extent，给 pass 编排与建图用）；
- 视图：`Texture`（采样方式）；
- 删除平行包装 `RenderTexture`（76 个文件），并加 lint 拦截复发。

## 已定决策

- 不再引入 `IRenderTarget` 资源对象。渲染目标是“用途 + pass 附件关系”，不是第四种资源；GL 的 FBO 是后端按附件身份派生的缓存。
- `RenderTargetCreateInfo` 改名为 `RenderTargetSpec`，让“声明不是资源”写在名字里。
- 迁移不保留 `RenderTexture` 别名：保留别名等于没删，读者仍会选错。

## 步骤

1. 便捷创建：为 `createImageResource` 增加吃 `RenderTextureCreateInfo` 的重载，与现 `RenderTexture::create` 等价；`RenderTexture::wrap/adopt` 变成 `wrapImageResource/adoptImageResource` 自由函数。
2. 按目录替换 `shared_ptr<RenderTexture>` → `shared_ptr<ImageResource>`：Render → GUI → Applications，每个目录后编译一次。
3. 删除 `RHI/Core/RenderTexture.{h,cpp}`；`RenderTextureCreateInfo` 改名为 `ImageResourceCreateInfo`。
4. `RenderTargetCreateInfo` 改名为 `RenderTargetSpec`（9 个文件）。
5. 新增 lint 行 `render-resource-vocabulary`：`Engine/Source` 出现 `RenderTexture` 即红，豁免表为空。
6. 同步 `.agents/code-index` 与相关计划中的类型名。

## 验收

- `grep -rn RenderTexture Engine/Source` 为空，lint 行绿；
- 两套配置全量一致：默认 2210 / 2209 过 / 1 已知跳过；GL-only 2209 过；
- windowed 26，present 默认 7 / GL-only 6；
- 行为不变用现成判据：present 帧断言逐字节相同（corner / centre / coverage / uniqueColors）。

## 风险

- 76 个文件的机械替换会漏：靠编译与 lint 兜住，而不是靠人工清单；
- `RenderTexture::adopt(resource, label)` 的 label 覆盖语义在 `ImageResource` 上不存在：adopt 改为直接使用传入资源，调用点若依赖覆盖需单独说明；
- 同批改名会碰到并行线的文件，迁移必须在 P3b 落地后从最新 main 开车道，避免半状态。
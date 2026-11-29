# resource-unify 当前状态

更新：2026-11-29

## 现在做到哪

迁移已完成并落 main（`recover/53`，7 笔）：

- 资源只剩 `ImageResource`：`RenderTexture` 类型与其 76 个使用点全部消失，创建走 `createImageResource`（desc 或 `ImageResourceCreateInfo`）、包装走 `wrapImageResource`；`adoptImageResource` 因退化为赋值而删除。
- 声明改名 `RenderTargetSpec`（`RenderTargetCreateInfo` 为 0）。
- lint 行 `render-resource-vocabulary` 已注册（双向自检：造引用必红、删除必绿），代码索引补上入口。
- 两套配置全量、windowed、present 全绿；present 帧断言逐字节不变（corner `(26,51,77,255)`、centre `(255,64,0,255)`、coverage `0.3175`、uniqueColors `2`）。

## 还剩什么

- `Texture` 仍自带创建入口（`fromMemory`/`fromData`/`createCubeMap*`，30 个调用点），等于第二条建存储的路径。下一步把它收敛为“采样绑定”：创建统一走 `createImageResource`，上传独立成动词，`Texture` 只保留 `from(ImageResource, Sampler)` + `wrap`，并加 lint 拦住新的存储创建。

## 限制

- lint 只扫 `Engine/Source`；`.agent` 下的历史文档（含 archive 与 memories）不改，它们记录的是当时的名字。
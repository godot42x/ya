# D9 外部挂载资产元数据与引擎内容定位

状态：accepted（2026-11-16）。相关：[契约 §4.2/§6.1](../contracts.md)、[D4](D4-mount-table-and-spelling.md)。

## 问题

早期契约曾要求“所有被引用资产必须拷进可写内容根，不允许引用只读目录或子模块”。这会带来两个矛盾：

1. 引擎自身带有一批公共资产（默认材质、调试网格、内置字体、编辑器图标、测试纹理等），每个项目都在使用 `Engine://Content/...`；如果靠每个项目拷贝一份到自己的 `Content/`，既造成多份重复，也让项目间无法共享同一内置资产 UUID。
2. 第三方只读子模块（如 `Engine://ThirdParty/...`）或外部插件资产不能在源旁写文件，但项目仍需引用它们，或为共享引擎资产设置项目私有的导入参数。

## 决定

1. **引擎保留最小发行内容 `Engine/Content/`**：只放引擎与多项目共享的基础/示例内置资产，其权威侧车 `<file>.ya-meta.json` 就在 `Engine/Content/` 源文件旁随引擎入库，因此所有项目引用同一引擎资产时天然拿到同一个权威 UUID，无需拷贝。
2. **不在项目内容目录中的物件走 `Project://.ya-meta/`**：凡不在当前项目可写内容目录内的被引用资产（含只读子模块 `Engine://ThirdParty/...`、外部挂载，或项目对 `Engine://Content/...` 资产的导入覆盖），元数据统一写在引用项目的 `<projectRoot>/.ya-meta/<Mount>/<rel>.ya-meta.json` 并入库：
   - 上游无旁侧车（如子模块只读文件）：由该项目侧车直接赋予项目内 `uuid`、`settings`、`subassets` 等完整身份与导入元数据；
   - 上游已有旁侧车（如 `Engine://Content/` 共享资产）：沿用上游权威 `uuid`，仅记录稀疏 `overrides` 与 `basedOn` 摘要（上游变更导致摘要失配时报 `UpstreamChanged` 警告）。
3. **项目隔离**：写操作永远落在挂载所有者自己的可写树里——项目修改引擎资产设置只写自己的 `Project://.ya-meta/Engine/...`，绝不污染 `Engine/Content/` 或影响其他项目。

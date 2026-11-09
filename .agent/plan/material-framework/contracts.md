# 材质与资产重构契约

状态：待开工设计；资产所有权与引用契约由 [资产框架完整迁移计划](../asset-pipeline/contracts.md) 负责，本文件只定义材质域新增的约束。

## 1. 分层与唯一权威

| 层 | 唯一权威 | 可持有的派生数据 |
| --- | --- | --- |
| 资产作者态 | MaterialAsset 文档及其反射 schema | 导入投影、诊断、lock |
| 实例作者态 | MaterialInstanceComponent 的来源引用与显式 override | prefab/scene 展开结果 |
| 有效作者态 | Asset defaults + Instance overrides 的一次合成结果 | 临时字段索引 |
| 资源解析态 | 有效作者态 + AssetSlot/依赖 generation | handles、订阅 token、失败诊断 |
| 渲染准备态 | 不可变 ResolvedMaterial | pass binding、GPU upload record |
| GPU 态 | 当前 flight 的 descriptor/arena/保活资源 | 可重建上传缓存 |

runtime Material、GPU buffer、descriptor、observer 回调不能成为作者态输入；组件移动/复制不能携带外部运行时记录的所有权。

## 2. 引用

持久引用使用 `AssetAddress`（逻辑文档路径与可选子资产键）和按域定义的 `AssetRef<T>`/MaterialRef/TextureRef 等。作者值只保存逻辑地址；运行时 `AssetHandle<T>`、generation 和 observer 属于解析记录或资源层。

一个 typed ref 必须能被反射序列化、依赖扫描、Inspector、选择器、打包闭包和运行时资源层共同识别。它落盘不包含 `type_index`、指针、AssetSlot、generation 或绝对路径。

## 3. 材质作者数据

材质 family 拥有自己的强类型作者参数、纹理字段、surface 值和导入映射。资产和实例共享 schema；实例只保存稀疏 override 的存在性与值。覆盖值与资产默认值相等时仍然是覆盖；Revert 删除覆盖记录。

资源状态 Loading/Ready/Failed 只能改变解析结果。异步事件不能增加 authoring revision、写入组件字段或改变序列化结果。未知 family、未知字段、类型不匹配和不支持的 technique 必须显式失败。

## 4. 发布

解析器接收同一时刻可见的资产版本、实例覆盖和依赖 generation，验证后一次生成完整 ResolvedMaterial。参数、纹理绑定、surface 和 technique 选择必须来自同一次输入快照；禁止各字段独立发布导致混合版本。

帧录制只读取已经准备好的结果。arena 扩容、descriptor 替换和旧资源回收发生在安全的 frame preparation/retirement 边界；提交完成前，录制引用的资源必须保持存活。

## 5. 扩展

family capability 至少描述：稳定 family id、作者 schema、引用字段、导入映射、作者值编码、支持的 technique 和 pass 资源契约。通用 resolver、linkage、依赖 scanner、serializer 与 RHI 不枚举具体 family。

公共 GPU 参数在 Slang 公共契约中声明一次并生成 C++ 类型。不同 pass 只有在布局确实不同的情况下才允许局部编码转换。

## 6. 删除条件

旧的 definition registry、model shared cache、adopt/provenance/publishedPaths、三种专用 ECS 材质组件和未消费 row 机制只有在新模型覆盖对应保证后删除。任何删除必须有一个反向验收：缓存清空可重建、共享资产和实例覆盖行为仍正确、异步资源不会回写作者态。

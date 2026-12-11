# 严格 JSON 文档与纹理导入设置

本能力将 JSON 文本与 envelope 机制归入 [JsonDocument](../../../../Engine/Source/Framework/Core/include/Core/Common/JsonDocument.h)，并迁移真实的 [TextureImportSettings](../../../../Engine/Source/Framework/Resource/Core/TextureImportSettings.cpp) 读写。反射字段、默认值及资源错误来源仍归纹理设置。

## 边界

- parse 接受通用 JSON，拒绝任意深度重复键；write 复用已有 JsonFormat，追加一个换行。失败保留调用方输出，成功清空错误。
- envelope 只约定 type/version/settings；身份由消费者传入。版本直接比较，不先转窄；对象字段检查是私有 helper，不预留未使用的公开扩展点。
- 现有 AssetMeta、AssetManager 的其它 JSON 入口以及 SceneSerializer/SpriteAnimationSet 格式化保持原归属；本能力未宣称全仓 JSON 迁移完成。

## 验证

固定源码 tree 为 `96b180a0d6ebb4a20761d66cab3a48d2984ccc54`；独立 review 及 API 收窄增量复审均无阻断。验收记录随同源码提交，不改被验证的源文件。

- 隔离 early 车道：Core、ya-resource-core-test、ya-testing 均构建 exit 0。
- 原字节 JsonDocumentTest 经只链接 foundation-core/gTest 的临时 harness 运行，5/5，exit 0；正式 ya-resource-core-test 的 TextureImportSettingsTest 为 6/6，exit 0。
- XML：车道 `.verify-logs/c0new-jsondocument.xml` 与 `.verify-logs/c0new-textureimport.xml`，均无 failure/error。
- 临时 harness 使用原 Support/TestEntry，只增加测试构建入口，不改生产代码或注册行为；其构建描述不进入候选。

正式全引擎测试可编译，但在 gtest 前遇既有 ModelRef 身份冲突，exit 255、0 用例；不计为全引擎通过，不提前搬入后续类型身份修复。Windows 未运行。显式缺 type 与纹理序列化失败输出保留的独立用例仍未覆盖。

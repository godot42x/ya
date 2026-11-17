# 当前状态

更新：2026-11-17（分支 `agent/assets`，HEAD `54071af5`）。

## 已完成

- **P1–P6**：已交并 verified。证据见同目录 checkpoints。
- **P7 迁移与旧链删除**：`ff8418f3e` 删除运行时 Assimp 与旧模型链。
- **P7 审查闭环**：`8b34e85c` 按真实 family 导入，FBX 坐标系读场景元数据。Assimp 7/7、glTF 10/10。
- **材质职责**：创建归 `MaterialFactory::createFamilyMaterial`，写参数归 `Material::applyFamilyParams` 虚函数，编码器注册表整张删除。Assimp 导入器按阶段拆函数，入口只剩阶段顺序。

## 正在做

- 导入阶段函数仍有 80 行以上的实现，并且有单行控制语句。正在按顶点、蒙皮、材质 family 和槽位绑定拆开，控制语句补花括号。行为不变。

## 下一步

1. 归类三套既有失败，不改生产类型来换测试绿：`EditorPropertyGraphTest`、`TextureAssetSlotTest`、`TerrainResolveEventTest`。
2. **7.5A** 确定性检查：死 shader 绑定、Constructor DSL、手写文档注册、裸 typedef 与函数指针、模块依赖。
3. **7.5B** 材质单一真相：family 参数归 Render3D 和 Slang `ParamUBO`；PBR 离线打包；补真实 emissive。
4. **P8** 编辑器内容闭环，**P9** Vulkan 平台矩阵并合入 main。

## 边界

- 实施在 `/Users/mark/1/craft/ya-wt-assets`，构建只走 `./ya`。
- 当前后端只验收 Vulkan。

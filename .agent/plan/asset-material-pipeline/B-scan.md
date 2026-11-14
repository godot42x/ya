# B 扫描与索引状态

更新：2026-11-14。

- 工作区/分支：/Users/mark/1/craft/ya-wt-assets，agent/assets（B 基于 34d8478b5）。
- 本笔只读：producer 注册表 + 反射遍历 + registry 驱动扫描 + where/check；mv/rm 不在本笔，单独做写路径验收。
- 扫描根只遍历内容根（路径含 Content）；Project/Engine VFS mount 只负责拼写解析，Engine/Shader、Engine/Test、Tools 不进入 owner 集合。
- LuaScriptComponent 的 scripts[].scriptPath 由 scene producer 读出为 Path 边；空组件（如 null 的 MirrorComponent）不产生声明。
- 2DRpgPrototype 实测 57 条 scene scriptPath 声明 -> 33 条唯一 .lua 边（同一 scene 内重复目标按 AssetIndex 集合语义合并）；总边 90 -> 123，0 error / 0 warning。
- AssetInspect 链接 ya-physics-2d，避免 Collider2D/RigidBody2D 被误报 UnregisteredSchema。
- 已知红：沿用 current.md 的基线红，B 未改这些路径。
- ReflectionAssetFieldAuditTest 不在 B 范围，归反射字段审计步骤；check_asset_fields 在它落地前保持环境未就绪。

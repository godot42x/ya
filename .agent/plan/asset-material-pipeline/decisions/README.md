# 决定索引

按问题一事一篇；状态 accepted / superseded，替代关系写在“替代”列。

| 主题 | 文件 | 状态 | 替代 |
| --- | --- | --- | --- |
| 为什么从零重建与五个根决定 | [D1](D1-why-rebuild.md) | accepted | — |
| 身份注册表与依赖索引的边界 | [D2](D2-registry-index-boundary.md) | accepted | — |
| 命令面的宿主与内容写入权威 | [D3](D3-command-host-and-write-authority.md) | accepted | — |
| 挂载表属于 VFS：拼写 `Mount://rel`、规范拼写与规范化只在 VFS 一处 | [D4](D4-mount-table-and-spelling.md) | accepted | 原 D4「声明拼写」+ 原 D5「引擎内容挂载」 |
| 扩展点：资产类型与组件引用由类型自述，注册器一次收集 | [D5](D5-extension-points.md) | accepted | — |
| 上层不感知虚拟文件系统；路径是类型，Lua 走原生 `package.path` | [D6](D6-project-layout-and-registration.md) | accepted | — |
| 脚本也是资产：侧车给身份，引用按 uuid | [D7](D7-script-assets-and-sidecars.md) | accepted（实施延后） | — |
| Lua 脚本资产化：延后，且必须由插件注册 | [D8](D8-lua-script-assets-deferred.md) | accepted（延后） | — |
| 外部挂载资产元数据（`Project://.ya-meta/`）与引擎内容定位 | [D9](D9-external-meta-and-engine-content.md) | accepted | — |
| 统一材质槽（同时持有资产引用与强类型原地材质）及可读网格 Hint | [D10](D10-inplace-and-asset-materials.md) | accepted | 更新 P4 材质槽、Inspector 与 Hint 规范 |

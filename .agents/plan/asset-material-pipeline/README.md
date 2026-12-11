# 资产与材质闭环

本线从 main 干净基线从零重建 asset、material、asset-reference、package 四部分能力。

- [契约](contracts.md)：本线数据格式、职责、流程与禁止做法；跨模块长期条款见架构契约（[RES](../../architect/domains/resource.md)、[WORLD](../../architect/domains/world.md)、[RENDER](../../architect/domains/render.md)）。
- [计划](plan.md)：P1–P9 任务卡、顺序与验收。
- [实施细则与防跑偏蓝图](implementation-guide.md)：P4–P8 逐阶段 target 归属、必复用既有入口、硬禁令与两段式对账点（派发 subagent 必读）。
- [材质单一真相（M 系列）](material-single-truth.md)：Slang 单一声明、生成参数/反射、M6a 注册表替换与 M5/M6 清理的任务卡。
- [决定](decisions/README.md)：一事一篇的决定索引（D1 为何重建、D2 身份/依赖边界）。
- [当前状态](current.md)：唯一的当前阶段、下一步、阻塞与限制。

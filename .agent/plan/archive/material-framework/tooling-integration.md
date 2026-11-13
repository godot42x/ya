# 工具链整合 checkpoint

## 目标与边界

按用户新增顺序，先将 f9e37ac67367cb56d1578e5c1696def2dc464bdb 相对 main（6b1a5d987c3eb321fac75e99aa43c649f194c6ca）的 12 笔工具重构内容整合到 new-main，并纳入共享 main 工作区尚未提交的 AGENTS.md 修改。共享 checkout 只读；main 指针不动。原 P1a 资产实现保留为后续独立验收，不能混算为本次工具能力。

## 最终行为

- 统一 Python package 归于 Script/ya_tools，CLI、agent build wrapper、配置、打包、检查共同调用同一实现；子进程由 launch 记录，构建共用机器槽位、checkout lease 与产物 proof。
- 自动化测试归所属项目或 Engine/Test/Integration，性能/诊断工具归 ya_tools。移除旧入口；不增兼容副本。
- 根 pyproject.toml + uv.lock 是 Python 依赖真源；Shader runner 按现有 039 shader manifest 适配 frozen/offline 环境，没有带入尚未恢复的 shader permutation、GL 或材质实现。
- AGENTS.md 以用户在共享 main 工作区的修改为优先，仅叠加新的截图 --method 说明和 docs-lint module 路径；用户删掉的提交门禁段落没有复活。
- 新 package 需要 main 上原有而此基线缺少的 config_report.py，作为实际 import 依赖恢复。真实 control 启动又证明 --no-focus 缺少 runtime 参数入口：复用现有 WindowCreateInfo.bNotFocusable / SDL flag，在 AppAutomationOptions 中增加参数、CLI 解析与角落窗口落点；只恢复这条非资产依赖，没有忽略未知参数。
- 工具文档使用请求快照里的完整 L3/L4 拆分，并恢复入口引用的文档依赖；skills 索引合并现存目录，memories 索引由唯一生成器重建。额外文档逐项列在 documentation-dependencies.json；asset-pipeline/OpenGL 文档仅为被引用的历史记录，本计划仍是当前资产重建的权威。
- 基线 build* 忽略规则会吞掉 Script/ya_tools/build 源码，已增加精确目录例外；最终索引与 ignored-source 检查一起验收，不靠强制 add 掩盖规则缺陷。
- 工具包中的 pack/cook/verify 内容按本次明确要求纳入；它们不代表资产 P1–P7 或跨平台包已经验收。

## 验证与证据

- uv sync --locked exit 0；./ya --help、lint --list、test --list-suites、control status exit 0。
- 既有工具回归记录为 138 tests，OK，2 skipped；该记录不足以证明独立 Web package 测试通过。历史拆分追加验证发现 test_package.py 调用当前 bundle.py 未提供的 _web_mounts/_verify_static_references 等接口；这是既有不一致，保留为打包闭包待修，不能列为通过。历史分类器 128 个自测通过；新 setup_submodules 5 个真实 Git worktree 测试通过；bundle self-test 7/7；ya_lock selftest 全部通过。
- 临时索引中的 Python syntax 196/196 通过；launch-record 检查 82 个工具通过，ignored-source 通过；./ya lint 的三个对应入口通过。
- 新 docs checker 对同一个修改前快照与最终文档比较（不含另跑的生成索引子进程）：144 项降至 42 项，无新增判定；全量 docs lint 仍有 69 项存量/生成元数据问题，不能宣称通过。详见 docs-debt-comparison.json；未放松 checker。
- 整合工作区（含未提交 P1a）ya-testing 与 ya-runtime 构建通过，1818 个 C++ 测试通过（含 no-focus 参数契约，4 个既有 disabled tests）。HelloMaterial 是 ModelRef 公共类型的直接调用方，必须单独重链；不以仅构建 runtime 的结果替代项目模块闭包验收。真实 control 的默认 --no-focus 启动、status、viewport 截图和 stop 均 exit 0，证据为 runtime-*.stdout/stderr 与 model-runtime.png。日志确认 HelloMaterial.scene.json 已加载；截图只看到天空盒与 GUI，没有可见模型，不能作为 P1a 模型实例化视觉验收。后续从模型状态/运行期消费链核对，不把未看到模型误判为场景未加载。另以 --exit-after-frame=120 --no-focus 运行真实进程，exit 0；Vulkan 校验层确已启用，但仍报告既有 00331 与 00067 VUID，不能宣称校验干净。
- Python syntax 必须对临时索引中的最终文件集合执行；重命名尚未入索引时直接检查旧索引会报已删除旧路径，不是 Python 语法错误。
- 耐久审计目录：/Users/mark/.local/share/ya-agent-evidence/material-rebuild-20261109/tooling-import。manifest.json 记录 191 条 rename-aware 操作（对应 234 条原始 changed-path），before/ 保存修改前内容，package-dependencies.json 记录额外 import 依赖。最终验证日志与提交树另行记录。

## 可审阅提交边界

用户明确要求合并同方向碎片、删除无意义中间状态、使交错方向相邻，同时保留可审阅的功能步骤。工具链重组为八步：锁定 Python 环境与子进程入口；构建服务与打包核心；runtime no-focus；control 服务；诊断工具归位；引擎集成探针归位；示例自动化归位；CLI/检查接线及稳定工作流文档。环境准备依赖的 worktree materializer 同步进入首步；直接调用新 CLI 的回归随最终接线步骤提交。源码重组候选的最终树与原 checkpoint 完全相同，额外只有本说明及历史策略文档更新；P1a 工作区内容不进入该系列。每步 Python 语法与 CLI 导入检查、环境 Git fixtures、服务 import、control tests 和最终 build/control adapters 的证据放在 tooling-import/history-split。包验证失败单独保留，不靠改变测试或声称跨平台通过来掩盖。

## 保留与未完成

RPG 不追加玩法验证。P1a ModelRef 保留独立工作区改动；编译与生命周期测试已过，仍须解决已加载场景没有可见模型的问题并完成视觉验收后再提交；TextureRef/文档/依赖打包的新架构继续待做。继承 Vulkan VUID、GL 后端恢复与整体验收不在本次工具整合中宣称通过。

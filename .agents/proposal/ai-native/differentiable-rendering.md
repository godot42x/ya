# 可微渲染：把「调参数」变成反问题

Status: **提案**（2026-11-30；只建议 spike，不进路线）

[总览](README.md)

## 为什么是 YA 的结构性机会

agent 调画面的方式今天是「改数值 → 截图 → 看 → 再改」，十轮起步。很多问题其实是反问题：给定参考图或
目标描述，求灯的位置、强度、材质粗糙度、曝光。可微渲染直接给出梯度，agent 只负责描述目标与约束，
数值交给优化器。

YA 的 shader 全部是 Slang，而 Slang 原生支持自动微分——这是 Unity / Unreal / Godot 都没有的条件
（它们的 shader 栈不可微）。

## 业界做法

- **SLANG.D（SIGGRAPH Asia 2023，NVIDIA + MIT 等）**：在 Slang 中加入一等自动微分（`fwd_diff` / `bwd_diff`），
  论文把一个 Direct3D 路径追踪器以很小的改动变成可微；目标是同一语言同时服务实时、反向与可微渲染。
  （[Slang autodiff 文档](http://shader-slang.org/slang/user-guide/autodiff)）
- **Mitsuba 3 / Dr.Jit**：成熟的可微渲染器，官方教程即「用梯度优化场景参数以匹配参考图」。
- **RTX Neural Shaders / Neural Materials（RTX Kit）**：在 shader 内训练与推理小网络，训练链路依赖 Slang 的
  可微能力；说明「可微 shader」已进入产品级工具链。

## 提议方向（只到 spike）

1. **最小反问题**：一个简单场景，固定几何，未知一盏点光的位置与强度；参考图由已知参数渲染。
   用 Slang `bwd_diff` 对一个简化的着色函数求梯度，在 compute 中做几步梯度下降，验证收敛。
2. **不碰主渲染管线**：spike 独立于 Forward / Deferred，只复用材质与灯光的 Slang 函数。如果着色函数能
   原样标 `[Differentiable]`，说明主管线未来可共享；不能则记录阻碍（纹理采样、分支、可见性不可微）。
3. **与 agent 的接口**：优化器作为一个命令——输入目标（参考图 / 区域亮度 / 约束），输出建议的 patch，
   由 agent 决定是否提交（见 [世界即事务日志](world-as-transaction-log.md)）。

## 判据

- spike：从随机初值出发，N 步内点光位置误差低于阈值；结果写入验收记录。
- 列出主管线着色函数中哪些可直接可微、哪些不能及原因。

## 不做

- 可见性 / 阴影边缘的可微（需要边采样等专门技术），spike 阶段直接排除。
- 训练神经网络进管线：见 [不追的方向](what-not-to-chase.md)。

## 风险

- Slang autodiff 对 SPIR-V / Metal 目标的支持度与性能需实测；GL 兼容档不参与。
- 「可微」很容易变成研究项目：spike 失败就停，不扩张。

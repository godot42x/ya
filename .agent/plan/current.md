# 当前状态（直接改写，不追加历史）

更新于 2026-12-03。主线是能力找回（旧实现线 → main）；其余都是支线。逐行对账与提交号在
记录库的 `tracking/`，本文件只写能力级结论。

## 主线：功能找回

台账 `feature-lines.tsv` 845 行：covered 223 / pending 192 / skip 156 / done 98 / dropped 91 /
example 72 / processed 12。本轮 done 只 +1（法线长度那条），**pending 队列本轮没有推进**。

## 支线状态

| 支线 | 状态 | 证据（能力，不是提交号） | 下一步 |
| --- | --- | --- | --- |
| 相机与几何正确性 | 已落地 | 正交深度按 0..1 取、法线长短按视口高度比例、天空盒改全屏 pass、切正交/透视不改取景、正交近裁面可设（`near_clip`）、天空盒参考 FOV 跟随相机 | 无 |
| 数学/门禁收口 | 已落地 | 投影调用只经 `FMath`，新增 `clip-space` 检查器进门禁 | `indexed-texture-cache`、`shader-headers` 两条 stale |
| 验证基础设施 | 已落地 | A/B 必须同脚本、自动化方法名册及其检查、逐像素相同不再读成通过 | 每次新增 `control call` 方法要同步名册 |
| GL 后端 | **代码已在 main** | 23 条 `recovery/*` 全是 main 的祖先，唯一没合的是 `recovery/opengl` 上一条计划文档改动 | 缺的是 GL 构建 + 双端出图的验收窗口，不是合并 |
| 双后端同编 | **默认已开** | `xmake.lua` 两个后端默认 true，`--render-api` 运行时选；双后端产物与单后端产物逐像素相同（两端各 3145728 px）；全量 2259 通过 | 见下一行 |
| RHI 符号归属 | **已修** | 跨后端 dispatcher 收进 `ya-rhi-backends`，各后端 target 只带自己的实现：`libya-rhi-vulkan` 的 GL 符号 167→0（`nm -gU` 实测），双后端产物逐像素不变，全量 2259 通过 0 失败，三配置构建均通过 | 无 |
| 截图与自动化的真值 | **已落地** | 截图只在 copy 真的执行且 GPU 空闲后才写 PNG（未执行则具名拒绝、不写文件）；没拍到的截图运行 `exit 1` 并在日志里给出 target/frame/tick/chrome 帧数；编辑器截图先等 chrome 声明再拍、等待有 600 tick 上限；GL 运行下控制服务与截图可用 | 编辑器截图依赖 painter 声明 chrome，未做跨模块验收 |
| 双端验收债 | **首次兑现** | 两个后端同一份产物（`--render-api` 选），双后端产出的 Vulkan/GL 图与各自单后端产物逐像素相同；同一场景同一 forward 管道 Vulkan vs GL 差 9.273% 像素、峰值 8/255 | 后续每笔 GPU 改动按同一配方各出一张 |
| 支持面对账 | 待核 | 支持面对账表 189 行，62 行 today 列为「—」、29 行为「同上」 | 判定前不算缺失 |

## 接下来（按依赖排序）

1. 双端对照常态化：配方已跑通（见下），把「同一改动两端各一张图」变成每个 GPU 提交的固定动作。

```bash
# 默认就已经是两个后端同时编进来；只有要瘦身时才写 --ya_opengl=no
./ya b ya-game-runtime
./ya shot HelloMaterial --scene Example/HelloMaterial/Content/Scenes/HelloMaterial.scene.json \
  --out /tmp/vk.png --render-api vulkan --pipeline forward
./ya shot HelloMaterial --scene Example/HelloMaterial/Content/Scenes/HelloMaterial.scene.json \
  --out /tmp/gl.png --render-api opengl --pipeline forward
```
2. `pending` 验收前置：自动化 control server 在 GL 下存活、截图必须真的跑过 GPU 才返回。
3. 主线批量找回：从 196 条 pending 里按主题挑 5 条一起做，不要一条一条开提交。
4. 支持面对账收口：62 条「—」逐条判成「已丢失」或「改由某符号承担」，写进 `tracking/`。
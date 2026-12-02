# 当前状态（直接改写，不追加历史）

更新于 2026-12-03。主线是能力找回（旧实现线 → main）；其余都是支线。逐行对账与提交号在
记录库的 `tracking/`，本文件只写能力级结论。

## 主线：功能找回

台账 `feature-lines.tsv` 844 行：covered 219 / pending 196 / skip 156 / done 98 / dropped 91 /
example 72 / processed 12。本轮 done 只 +1（法线长度那条），**pending 队列本轮没有推进**。

## 支线状态

| 支线 | 状态 | 证据（能力，不是提交号） | 下一步 |
| --- | --- | --- | --- |
| 相机与几何正确性 | 已落地 | 正交深度按 0..1 取、法线长短按视口高度比例、天空盒改全屏 pass、切正交/透视不改取景、正交近裁面可设（`near_clip`）、天空盒参考 FOV 跟随相机 | 无 |
| 数学/门禁收口 | 已落地 | 投影调用只经 `FMath`，新增 `clip-space` 检查器进门禁 | `indexed-texture-cache`、`shader-headers` 两条 stale |
| 验证基础设施 | 已落地 | A/B 必须同脚本、自动化方法名册及其检查、逐像素相同不再读成通过 | 每次新增 `control call` 方法要同步名册 |
| GL 后端 | **代码已在 main** | 23 条 `recovery/*` 全是 main 的祖先，唯一没合的是 `recovery/opengl` 上一条计划文档改动 | 缺的是 GL 构建 + 双端出图的验收窗口，不是合并 |
| 双端验收债 | **首次兑现** | `ya-wt-gl` 配成 GL-only 后 `ya-game-runtime` 构建通过（103s），`./ya shot --render-api opengl` 出图；同一场景同一 forward 管道下 Vulkan vs GL 差 9.273% 像素、峰值 8/255 | 后续每笔 GPU 改动都按这条配方各出一张 |
| 支持面对账 | 待核 | 支持面对账表 189 行，62 行 today 列为「—」、29 行为「同上」 | 判定前不算缺失 |

## 接下来（按依赖排序）

1. 双端对照常态化：配方已跑通（见下），把「同一改动两端各一张图」变成每个 GPU 提交的固定动作。

```bash
cd ya-wt-gl && ./ya cfg --config-arg=--ya_vulkan=no --config-arg=--ya_opengl=on
cd ya-wt-gl && ./ya b ya-game-runtime
cd ya-wt-gl && ./ya shot HelloMaterial --scene Example/HelloMaterial/Content/Scenes/HelloMaterial.scene.json \
  --out /tmp/gl.png --render-api opengl --pipeline forward
cd ya && ./ya shot HelloMaterial --scene Example/HelloMaterial/Content/Scenes/HelloMaterial.scene.json \
  --out /tmp/vk.png --render-api vulkan --pipeline forward
```
2. `pending` 验收前置：自动化 control server 在 GL 下存活、截图必须真的跑过 GPU 才返回。
3. 主线批量找回：从 196 条 pending 里按主题挑 5 条一起做，不要一条一条开提交。
4. 支持面对账收口：62 条「—」逐条判成「已丢失」或「改由某符号承担」，写进 `tracking/`。
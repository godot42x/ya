# 当前状态（直接改写，不追加历史）

更新于 2026-12-08。主线是能力找回（旧实现线 → main）；其余都是支线。逐行对账与提交号在记录库的 `tracking/`，本文件只写能力级结论。

## 三条并行线

| 线 | 现在到哪 | 卡点 / 下一步 |
| --- | --- | --- |
| **A 主线找回** | 台账 844 行：covered 254 / pending 162 / skip 156 / done 98 / dropped 90 / example 72 / processed 12。162 条待办分三档：A 直接可做 38（其中 25 条只是「未核验」）、B 需设计 47、C 被阻塞 77（托盘 59、web/wasm/WebGL2 13 等）。GL 线已收尾：设备普查五类、十分钟 soak 逐类判平、像素断言成审计行 | 下一批：A 档清账（见排期表第 4 批） |
| **B 支持面对账** | 93 条判完：lost 48 / moved 41 / 不适用 4。4 个整栈今天完全不存在且没有「决定不做」记录：托盘 9、网络 7、HTTP 3、能力位 1 | 按能力 join 台账，再给 4 个整栈定性 |
| **C 双端验收证据** | 基线机制已收口，矩阵重拍后 **0 个结构级**：identical **3**（ShadowCornerProbe / SurfaceSidedness / SurfaceState）/ numeric **6**（peak ≤ 1、px>8 = 0，含 `AssetClosure` 与 `HelloMaterial`）/ 单像素离群 **2**（ShadowCascadeHigh/Farther，peak 186 但 1–2 px，既有项）。`AssetClosure` 从 137584 像素降到 `px>8=0 peak=1`，真因是 GL 渲染目标丢 mip 层级 | 保持；新截图判据按新配方 |

## 排期（按依赖分批，每批 1–2 天量级）

| 批次 | 内容 | 为什么在这个位置 |
| --- | --- | --- |
| 第 0–2 批（已完成） | B 收口与 `AssetClosure` 亲验；测试族 `631`/`641`/`642`/`646`（`636`/`647`/`648` 留「未核验」）；`800` 材质池；`433`/`543`/`568` 工具链 | 台账 254 covered 的来路 |
| 第 3 批（进行中） | `626` 索引采样 + 档位落地：先出 tier → capability 表与选择入口，再把 sampling profile 作为它的一个轴；第 1 步只加生成器与契约 include | 两件事共用同一张表与同一个入口，分开做会造第二个真相 |
| 第 4 批 | A 档清账：25 条「未核验」（GUI `473` 派发家族、工具链测试债、`338`/`330`/`486`、`97`）+ 13 条小改（`119`/`547`/`565`/`805`/`135` 等） | 最便宜，先把验收口径做实，后面每批的判据才可信 |
| 第 5 批 | RHI 收口：`103` 窄接口、`165`/`178`/`179` 着色器两级缓存、`438` spirv-cross、`779`/`781` 动态 UBO/arena、`704` | 同一族公开面与资源绑定；做完 RHI 只剩 C 类 |
| 第 6 批 | 生成期烘焙 `575`/`584` 与依赖它们的 C 类 | 与 GL 线刚收的口径同一条证据链（运行时翻译 → 生成期烘焙） |
| 第 7 批 | GUI 契约：`209`/`211`/`212` 布局默认、`283`/`286` undo 所有权、`503` popup 边、`682` 清屏范围、`788`/`790`/`821` chrome 与文档反射 | 与第 4 批的 `473` 家族同一条派发/生命周期主线 |
| 第 8 批 | 资源确定性：`456`/`493`/`498` clip 播放模式与确定性捕获、`726` VFS 单一门 | 采集判据要先定播放模式，不能倒过来 |
| 第 9 批 | 脚本线 `280`（反射驱动的脚本 API 与 Lua stub），解锁其余 17 条 | 最长的一条依赖树，放最后 |

整栈处置（2026-12-03 定）：**网络（含 HTTP）与托盘都不 drop，排最低优先级、不排期**；能力位不再单独立项，改为并入第 3 批的「tier → capability 表 + 选择入口」，理由见下。

不排期的线（保留在台账，不 drop）：

- **网络（含 HTTP）**：今天引擎没有 `IConnection`，这不是「找回」而是新产品能力；等有联机需求时单独立线。
- **macOS 托盘**：编辑器体验项，成本可控但不影响渲染与找回，等前四批走完再谈。

## 支线状态

| 支线 | 状态 | 证据（能力，不是提交号） | 下一步 |
| --- | --- | --- | --- |
| 相机与几何正确性 | 已落地 | 正交深度按 0..1、法线按视口比例、天空盒全屏 pass、切投影不改取景、`near_clip`、天空盒参考 FOV 跟随相机 | 无 |
| 双后端同编 | 默认已开 | 两个后端默认 true，`--render-api` 运行时选；双后端产物与单后端产物逐像素相同（各 3145728 px） | 无 |
| RHI 符号归属 | 已修 | dispatcher 收进 `ya-rhi-backends`，`libya-rhi-vulkan` 的 GL 符号 167→0，全量 2259 通过 0 失败 | 无 |
| 截图与自动化真值 | 已落地 | copy 真执行且 `waitIdle` 后才写 PNG；没拍到 `exit 1` 并报出缺哪一环；**基线可复现**：`--fixed-dt` 钉时间 + `--screenshot-strict-tick` 先等 5 项稳定（含纹理 decode）再起算帧、稳定点归零动画时钟；两端各 3/3 同一哈希 | 保持；新的截图类判据都走这条 |
| 双端验收债 | 基线上线，已无结构级 | 矩阵 3 identical / 6 数值级 / 2 单像素 / **0 结构级**；`AssetClosure` 修好后两端 `px>8=0`；双后端与单后端产物逐像素相同 | `--frame` 语义已变，任何比对前先按新配方重拍；改渲染后重拍矩阵 |
| 索引采样契约 | 设计已定 | 一份契约 + 两种编码（非均匀索引 / 常量 switch），容量由能力位与设备上限选；GL 侧 profile 必须是生成期轴 | 第 3 批开工 |

## 双端配方

```bash
# 默认就是两个后端同编；只有要瘦身时才写 --ya_opengl=no
./ya b ya-game-runtime
./ya shot HelloMaterial --scene Example/HelloMaterial/Content/Scenes/HelloMaterial.scene.json \
  --out /tmp/vk.png --render-api vulkan --pipeline forward
./ya shot HelloMaterial --scene Example/HelloMaterial/Content/Scenes/HelloMaterial.scene.json \
  --out /tmp/gl.png --render-api opengl --pipeline forward
```
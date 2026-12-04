---
title: 派生资源处理器的 work 按 Scene 地址记：切一次场景后 terrain 静默消失
triggers: 编辑器切换或重载场景后 terrain 不渲染而 skybox 正常、组件还在但 getTerrainMesh 返回 null、反序列化时 onComponentAdded 先于字段写入触发、或要给 TerrainProcessor/EnvironmentLightingProcessor/GameplayResourceBinding 增删按 Scene 维护的 work 时读这篇；含「work 身份必须是 Scene 实例 id，不是地址」、地址复用的概率性复现配方（一组独立进程的命中率，不是单次截图）、静态路径的像素基线，以及三个处理器共用的 DerivedSceneWorkSet/DerivedCache
domain: render
---

# 派生资源处理器的 work 按 Scene 地址记，切场景后 terrain 静默消失

> 2026-12-04，HelloMaterial 编辑器里 `scene.load` 切走再切回后 terrain 不见，无任何报错。

## 现象

- 首次打开场景 terrain 正常；`scene.load` 到另一个场景、再 load 回原场景，terrain 消失。
- Skybox 与环境光照正常；`entity.query {"with":["TerrainComponent"]}` 仍能查到组件，
  `_heightMapRef`/`_gridResolution`/`worldPosition` 都完好——只有派生 mesh 没了
  （`getTerrainMesh` 返回 null → RenderFrameExtractor 不发 draw item）。
- 再切一次仍然缺失；重启编辑器后的第一次加载又是正常的。

## 根因

`TerrainProcessor::_sceneWork` 以 `const Scene*` 为键，`dropScenesAbsentFrom` 也按指针比较。
切场景时 `SceneManager::loadScene` 先销毁旧 `Scene` 再构造新的，分配器常把同一块堆内存给新
Scene。于是：

1. `dropScenesAbsentFrom` 在新 tick 的 span 里「找到」了旧 work 记录的指针（同地址）→ 不丢弃；
2. `ensureWork` 命中同一键 → 拿到旧 work，`bSeeded == true` → 新 Scene 的 seed pass 从不执行；
3. 反序列化里 `reg.addComponent` 先广播 `onComponentAdded`，`readComponentJson` 之后才写字段，
   此刻 `hasHeightMap()` 还是 false → `scheduleRebuild` 把状态记成 `Empty`；
4. `onPostSerialize() → invalidate()` 只 bump authoringVersion，不再走 SceneBus，没人重新标脏；
5. `pumpOne` 的 `state != Dirty && != LoadingHeightMap` 分支直接 return → 永远停在 `Empty`。

旧 work 的 `states`/`tracks`/height-map observer 还属于已销毁的 registry；地址未被复用
时 `findWorkByRegistry` 会对悬垂 `Scene*` 解引用（UB）。

用户最初的判断「没有标脏」在结果上是对的，但机制更靠前：新 Scene 根本没被 seed。

## 为什么现有测试没抓到

`SceneDerivedStateTest` 只覆盖两个不同地址的 Scene。地址复用需要同一块存储，
普通单测自然拿不到。

## 修复

三个处理器共用 `Render3D/Common/DerivedWork.h`：

- `DerivedSceneWork`（`scene`/`registry`/`instanceId`/`bSeeded`）是每个 per-Scene work 的基类；
- `DerivedSceneWorkSet<Work>` 持有 `unordered_map<instanceId, Work>`，并负责「丢弃本 tick 未点名的
  Scene」「每个 Scene 一次 seed」「从 registry 反查 work」；
- 身份一律取 `Scene::getInstanceId()`（单调、永不复用，见 `Scene::findByInstanceId`），
  `findByRegistry` 先用 `isLive(instanceId, scene)` 验活，再比较 registry 地址。

`TerrainProcessor`、`EnvironmentLightingProcessor`、`GameplayResourceBinding` 的私有
`_sceneWork`/`ensureWork`/`findWork`/`dropScenesAbsentFrom` 因此全部删除，只留各自的
seed/drop 回调（构造时 `bindWorkPasses()` 绑定，因此没走到 `init` 的处理器也照样 seed 与释放）。

派生缓存的 `lastUsedTick` + 延迟 GC 也归口到 `DerivedCache<T>`：内容键查、`touch`、
`gc(tick, delay)`、`setEvictPass`（回收前释放 GPU 侧对象）。

## 护栏

`SceneDerivedStateTest` 里四条同形用例，覆盖全部四个通道：terrain、skybox、environment
lighting、billboard（`GameplayResourceBinding`——这个通道此前一条用例都没有）。
每条用 `alignas(Scene) unsigned char storage[sizeof(Scene)]` + placement new 连造两代 Scene
（`EXPECT_EQ` 断言两者同地址），断言新 Scene 的状态来自自己的 seed
（`lastDirtyReason == "scene seed"`）、旧 Scene 的实体状态不可达。

判据做的是**变异自检**，不是推测：把 `derived_work::instanceId` 换成 `reinterpret_cast<uint64_t>(&scene)`，
四条地址复用用例同时红；换回 `getInstanceId()` 全绿。

变异自检顺带查出一个真实缺陷：`instanceIds`（`prepare` 的「本 tick 点名的 Scene」列表）原来直接调
`scene->getInstanceId()`，绕过了 `instanceId()`。同一个身份两处来源，于是 key 与点名表可以不一致——
第一次做地址变异时四条用例居然还是绿的，因为 drop 路径用的是真 instanceId、只有 map key 退化了。
现在 `instanceIds` 走 `instanceId(*scene)`，单一判定点。

billboard 通道的 seed 会立刻在同一趟 `prepareScenes` 里被 `resolvePendingBillboards` 排空，所以断言
不能看 `dirtyBillboards.contains`（永远为假），要看解析后留下的 `entityWork`。这条用例需要
`MaterialFactory::init()` + `registerBuiltinMaterials()`，否则 `BillboardComponent::resolve()`
对空工厂解引用直接段错误。

编辑器侧可复现配方（**必须换进程，一次只跑一趟**）：`./ya control start --project
HelloMaterial --editor --build` → `capture_screenshot` → `scene.load` 到
`ShadowCornerProbe` → 再 load 回 `HelloMaterial` → `capture_screenshot`。

这个配置下的命中率是 **5/8**，不是 100%，因为命中取决于「新 Scene 有没有恰好落在
刚释放的那个地址」：同一个进程里第一趟几乎必中，第二趟起就再也复现不出来（连跑 12 趟
全是 0 像素差）。所以判据必须写成一组独立进程的命中率，而不是单次截图——写成单次会得到
一个「有时修好了、有时没修好」的假象。

| 二进制 | 单趟往返丢 terrain |
| --- | --- |
| 修复前 `8fb5d625d` | 5 / 8 个新进程（每次差 227755 像素 / 27.4%，bbox y[688..984] 正好是 terrain） |
| 修复后 `8e38d6e36` | 0 / 8 个新进程（全部 0 像素差） |

丢掉的 terrain 不会自己回来：往返后 t+1s / t+4s / t+10s 三张图逐像素相同，是死状态而非加载延迟。

### 专有场景也能复现，中间场景必须小

专有场景 `TerrainProbe.scene.json`（Skybox + Terrain + Camera + Environment Lighting +
Directional Light 五个实体、无 HUD）可以当复现器，但**中间那个场景必须小**：

| 中间场景 | TerrainProbe 单趟往返丢 terrain（`8fb5d625d`） |
| --- | --- |
| `ShadowCornerProbe`（小） | 3 / 6 |
| `HelloMaterial`（94 实体） | 0 / 8 |

原因是命中取决于「新 Scene 有没有落在刚释放的地址」：新 Scene 是在**中间场景加载完**
之后才构造的，中间场景带的分配越多，刚释放的地址越可能被别的对象占走，于是不再复用。
早先「专有场景 4/4 不复现」的结论是在 94 实体的中间场景下量的，错在配方不在场景。

同一配方下候选机 0/6（含最终修复后的复测）。丢 terrain 的那一帧 bbox 只覆盖 y[688..984]，
天空 y[0..687] 两张图完全相同——天空盒通道在同一个坏帧里没有丢。

### 另外三个通道：基线，不是复现器

`SkyboxProbe` / `EnvProbe` / `BindingProbe`（各自只留被测对象 + 相机）在 base 上同样是
0/4、0/4、0/4。这不是「探针看不见」，是这些通道**本来就不会可见地坏掉**：它们的状态在
base 里也有从已就绪资源重新绑定的回退，缺陷只停在状态层，没有落到画面上。

探针的敏感性逐通道单独验证过（只改被测通道，其余不动，噪声地板 0）：

| 通道 | 改动 | 像素差 | bbox |
| --- | --- | --- | --- |
| skybox | 删掉 Skybox 实体 | 3145728（100%） | 全图 |
| 环境光照 irradiance | `bEnableIrradiance` 关 | 8.591% | — |
| 环境光照 prefilter | `bEnablePrefilter` 关 | 17.183% | — |
| 材质（资产引用） | 换材质资产 | 284049（9.03%） | x[194..783] 左立方体 |
| 材质（inPlace） | 换 albedo | 203401（6.47%） | x[868..1318] 右立方体 |
| billboard（纹理引用） | 删掉公告板实体 | 18232（0.58%） | x[1773..1943] |

画面上两条材质路径与公告板的 bbox 互不重叠，可以分别判读。

所以三个探针的定位是**静态基线**，扩展像素基线矩阵用，不能拿来当回归判据；这三条通道的
红绿只能由上面的单测变异自检给出。

### 敏感性测试本身会骗人：先把光打到被测物上

`BindingProbe` 第一版把平行光放在 `[-45, 45, 0]`，PBR 立方体朝向相机的那个面完全没被照到、
呈纯黑。此时改 albedo（红→蓝）像素差是 **0**，看起来像「inPlace 材质参数不生效」。
实际是没光：黑面上乘任何 albedo 都还是黑。把平行光转到 `[0,0,0]`（照向相机这侧）之后，
同一个改动立刻出现 6.47% 的差异。

判据：报告「某通道关掉后 0 像素差」之前，先确认这个通道在当前光照/相机/取景下确实
参与成像。否则得到的是「探针看不见」，会被读成「功能正常」。

## 顺带修掉的两个真实缺陷

- `GameplayResourceBinding::dropWork` 会 `releaseSceneTerrains(*work.scene)`。drop 跑在场景卸载
  **之后**，那时 `work.scene` 已经悬垂，这是 base 上就有的 UB（`dropScenesAbsentFrom` 里一样）。
  `releaseSceneTerrains` 内部本就用指针比较、从不解引用，所以签名改成 `const Scene*`，
  调用方不再穿过悬垂指针。
- `DerivedDirtyQueue` 是公开头里的非模板类型却带 out-of-line 定义、没有导出宏，树内目标能链上，
  跨 DSO 的测试二进制链不上（`Undefined symbols: DerivedDirtyQueue::contains`）。已加
  `YA_RENDER_3D_API` 并把 `Core/Api.h` 显式包含进来（这个头没有别的东西能传递带入宏）。

## 顺带留下的洞

反序列化「先 add 后写字段」的顺序问题仍在：组件被反序列化进一个**已有 work 的活场景**
（例如 prefab 实例化 terrain）时，`Empty` 仍是死路。Scene 切换路径已由 seed pass 兜住。

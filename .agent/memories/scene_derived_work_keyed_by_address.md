---
title: 派生资源处理器的 work 按 Scene 地址记：切一次场景后 terrain 静默消失
triggers: 编辑器切换或重载场景后 terrain 不渲染而 skybox 正常、组件还在但 getTerrainMesh 返回 null、反序列化时 onComponentAdded 先于字段写入触发、或要给 TerrainProcessor/EnvironmentLightingProcessor/GameplayResourceBinding 增删按 Scene 维护的 work 时读这篇；含「work 身份必须是 Scene 实例 id，不是地址」、地址复用的确定性复现配方，以及三个处理器共用的 DerivedSceneWorkSet/DerivedCache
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

`SceneDerivedStateTest` 里两条同形用例，分别钉 terrain 与 skybox 通道：
`alignas(Scene) unsigned char storage[sizeof(Scene)]` + placement new 连造两代 Scene
（`EXPECT_EQ` 断言两者同地址），断言新 Scene 的状态来自自己的 seed
（`lastDirtyReason == "scene seed"`）且旧 Scene 的实体状态不可达。

把 `derived_work::instanceId` 换成地址（并让 `instanceIds`/`isLive` 同步）时两条用例都红，
换回 `getInstanceId()` 全绿——这是判据，不是推测。

编辑器侧可复现配方：`./ya control start --project HelloMaterial --editor --build` →
`capture_screenshot` → `scene.load` 到另一个场景 → 再 load 回来 → `capture_screenshot`。
修复前两张图差 ~24%（terrain 区域），修复后 0 像素差（同机位，基线可当判据）。

## 顺带留下的洞

反序列化「先 add 后写字段」的顺序问题仍在：组件被反序列化进一个**已有 work 的活场景**
（例如 prefab 实例化 terrain）时，`Empty` 仍是死路。Scene 切换路径已由 seed pass 兜住。

# 在编辑器里播放 Sequence

Sequence 文档是 `Content/Sequences/*.sequence.json`：`duration` 以帧为单位，可选 `frameRate`（缺省 30）。

1. 启动编辑器：`./ya run-editor HelloMaterial`。
2. 在 Content 浏览器进入 `Content/Sequences`，双击 `csm_slow.sequence.json`；Sequence 面板会打开并载入该文档。
3. 面板上半部是资产名/路径、Play / Pause / Stop、Loop / Preview / **Viewport follows sequence camera** 开关；下半部是 0..duration 的帧滑条，以及当前帧/总帧、帧率和秒数。
   - **Viewport follows sequence camera**（默认开）：播放期间主视口改用该序列绑定到的相机实体（CameraComponent + TransformComponent）渲染；关闭、Stop、或序列没有唯一相机实体时立即回到 FreeCamera。它只改交给渲染的 view/projection，不动 FreeCamera 自身状态。
4. 只预览：勾选 **Preview** 后点 Play 或拖动滑条。写入的是**当前活动场景**（编辑器正在编辑的场景），并标记为已修改；不保存即丢弃，编辑器撤销栈不记录这段播放。
5. 在播放模式下预览：先用 Play 工具栏的 Play 进入 runtime.play，再在 Sequence 面板点 Play。写入的是**播放克隆场景**；Stop 后作者场景原样恢复。

- Preview 默认关闭：不在播放模式且未勾选时，面板只显示时间，不写任何场景。
- 旧文档没有 `frameRate` 时按 30 fps 播放；`frameRate <= 0` 在加载时被拒绝并显示原因。
- 面板隐藏时不再 tick，播放会暂停推进（重新显示后从当前帧继续）。

## 文档格式

```json
{
 "duration": 120,
 "loop": false,
 "scene": "Scenes/ShadowCascadeFarther.scene.json",
 "tracks": [
  {"entityId": 1000, "entity": "Camera", "component": "TransformComponent",
   "property": "_position", "keys": [{"frame": 0, "value": [0, 20, 80]}]}
 ]
}
```

- `entityId`（可选）：场景文档里的实体 `id`（即 IDComponent 的 uuid）。有它时按 id 绑定，实体改名不影响；`entity` 只作可读标签。
- `entity`（无 `entityId` 时必须）：按名字回退绑定，加载时告警并在 notes 里提示补 `entityId`。绑定在加载时解析一次，之后改名不影响本次播放，但重新加载会找不到。
- `scene`（可选）：作者场景。加载时与当前场景比较（只比文件名部分，路径或名字都接受），不一致**拒绝加载**并在面板显示原因——id 只在一个场景内唯一，跨场景按 id 绑定会驱动另一个场景里同 id 的实体。为空的老文档仍可加载，notes 里记一条「无法校验」。跨场景重定向是未来能力，当前一律拒绝。

  这条检查在**两条路径上都生效**：编辑器（打开文档时绑定）与运行时录制（`--sequence`）。运行时场景的身份来自场景文档路径，`SceneSerializer::loadFromFile` 在文档没有 `name` 时用文件名 stem 兜底设置场景名，因此「当前场景是谁」永远可回答；录制路径把 `--scene` 的路径一并传给绑定，所以即使场景被改名也仍按文档身份比较。

## 加载期绑定与错误

打开文档时就把每条 track 解析成「实体 + 组件类型 + 反射字段 + 通道数」，因此下面这些都是**加载期错误**（面板显示、不写场景、不弹窗），信息带 track 序号、实体、组件、字段与原因：

- 实体不存在（id 或名字找不到）；
- 组件名未注册，或该实体没有这个组件；
- 组件没有这个反射字段；
- 字段类型不是 float/vec2/vec3/vec4，或文档给的通道数与字段不符；
- `scene` 与当前场景不一致。

播放中目标实体被删除时，apply 返回带 track 信息的错误并停止播放，不再每帧静默跳过。

## 视口跟随与恢复

视口跟随是**每帧查询**而不是被写入的状态：`EditorLayer::setSequenceCameraProvider` 注册的查询只在「播放中 + 开关打开 + 序列绑定到唯一相机实体」时返回该实体，其余情况返回空，主视口继续用 FreeCamera。因此 Stop、关闭开关、关闭面板都不需要恢复动作，也不会残留视图状态。


# Audio 功能入口

[返回总入口](README.md)。音频类型的身份（名字、扩展名、资源类型）由本模块的 `AssetTypeDesc` 回答，编辑器与文件选择器查注册表，不在调用点抄格式表。

| 功能与职责 | 公共声明入口 | 实现入口 |
| --- | --- | --- |
| 音频系统入口：加载/播放/停止、音量与设备生命周期，应用层只依赖这个接口 | [AudioSystem.h](../../Engine/Source/Framework/Audio/0_include/Audio/AudioSystem.h) | [AudioSystem.cpp](../../Engine/Source/Framework/Audio/AudioSystem.cpp) |
| SDL 后端：设备打开与关闭、短音效与流播放、解码（ogg 经 stb_vorbis；全仓没有 wav 解码路径） | [SdlAudioBackend.h](../../Engine/Source/Framework/Audio/0_include/Audio/SdlAudioBackend.h) | [SdlAudioSystem.cpp](../../Engine/Source/Framework/Audio/SdlAudioSystem.cpp) |
| 资产类型：`AudioAssetRef` 声明 `AssetTypeDesc{"Audio", extensions={".ogg"}, resourceType=AudioClip}`；注册随本模块被链接而发生，因此非编辑器上下文（`ya-audio-test`）也能查到 | [AudioAssetRef.h](../../Engine/Source/Framework/Audio/0_include/Audio/AudioAssetRef.h) | [AudioAssetRef.cpp](../../Engine/Source/Framework/Audio/AudioAssetRef.cpp) |

相关：文件格式判定属于类型（见 [Resource 索引](resource.md) 的资产类型注册表），应用层不得另抄一份扩展名表——`asset-type-extensions` 门禁会判红。

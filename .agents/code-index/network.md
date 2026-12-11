# Network 功能入口

[返回总入口](README.md)。连接缝把「一条字节通道」与它的传输实现分开：调用方只认 `IConnection`，socket 库只出现在本模块的一个 TU 里。自动化控制通道是第一个消费者，它的 JSON-RPC 行分帧与请求队列仍在 App 控制面，不在本模块。

| 功能与职责 | 公共声明入口 | 实现入口 |
| --- | --- | --- |
| 连接接口：连接/监听/接受、`send`/`recv`（阻塞、字节流）、`close`/`isOpen`/`reason`；监听侧与连接侧是同一个对象，因为底层就是一个 socket | [IConnection.h](../../Engine/Source/Framework/Network/0_include/Network/IConnection.h) | [TcpAsioConnection.cpp](../../Engine/Source/Framework/Network/TcpAsioConnection.cpp) |
| 端点值类型：`tcp://host:port` 文本解析与回写、`loopback`；失败返回空而不是半有效值 | [NetEndpoint.h](../../Engine/Source/Framework/Network/0_include/Network/NetEndpoint.h) | [NetEndpoint.cpp](../../Engine/Source/Framework/Network/NetEndpoint.cpp) |
| 后端能力：`EConnectionKind`、编译期 `hasConnection`、`createConnection`、缺失原因；Tcp 已实现，Udp/WebSocket 只声明 | [NetBackends.h](../../Engine/Source/Framework/Network/0_include/Network/NetBackends.h) | [NetBackends.cpp](../../Engine/Source/Framework/Network/NetBackends.cpp) |

相关：自动化控制服务经 `createConnection(Tcp)` 监听，见 `App/Control/AutomationControlServer.cpp`。新增传输后端时，头文件加进本模块、实现作为 `Framework/Network/` 下的新 TU，并同步 `hasConnection` 与测试；`network-transport-isolation` 门禁禁止本模块之外出现 `#include <asio...>`。

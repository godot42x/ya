# YA Engine

[English README](../README.md)

YA Engine 是一个 C++20 游戏引擎项目，重点放在实用渲染、运行时架构和编辑器工具链。当前主渲染后端是 Vulkan，代码库中保留 OpenGL 兼容路径，但主要开发围绕 Vulkan 展开。

项目目前包含基于 EnTT 的 ECS、ImGui 编辑器层、基于 sol2 的 Lua 脚本、自定义反射系统、资源管理、shader 头文件生成链，以及可运行示例。

## 功能概览

- Vulkan 优先的渲染器，包含 Render/RHI 抽象和 OpenGL 兼容代码。
- 基于 EnTT 的 ECS 组件与系统层。
- 资源管线，覆盖 asset、handle、dirty queue、model、mesh、texture、font 和 metadata。
- ImGui 编辑器基础设施与 runtime app 入口。
- 通过 sol2 集成 Lua。
- 自定义反射工具，以及从 shader 生成的 C++ 侧类型头文件。
- 只使用 XMake 的构建工作流，由 ./ya 启动器驱动。

## 环境要求

- C++20 编译器。
- [XMake](https://xmake.io/)：唯一的构建系统。
- Vulkan SDK。
- Python 3，用于 setup 和 shader 头文件生成脚本。
- `make`，用于 README 中的快捷命令。

在 macOS 上，`make cfg` 会运行仓库 setup 脚本，优先复用 `Engine/ThirdParty/VulkanSDK/` 下已经安装的本地 Vulkan SDK；仅在缺失时才自动安装。升级到更新版本需要用户显式执行 `make vulkan-sdk-macos`。

## Quick Start

```bash
git clone https://github.com/godot42x/ya.git
cd ya

make cfg
make r t=HelloMaterial
```

`make cfg` 会准备三方资源、配置 debug 构建，并刷新 `compile_commands.json`。

## 常用命令

```bash
make cfg                           # 配置依赖、debug 模式和 compile_commands.json
make vulkan-sdk-macos              # macOS：显式安装/升级到最新的本地 Vulkan SDK
make vulkan-sdk-macos v=1.4.341.1  # macOS：安装指定版本的 Vulkan SDK
make b t=HelloMaterial             # 构建示例目标
make r t=HelloMaterial             # 构建并运行示例目标
make r t=GreedySnake               # 构建并运行另一个示例
make test                          # 构建并运行默认 ya-testing 测试目标
make test t=ya r_args="Suite.Test" # 运行单个 GoogleTest filter
```

`./ya test` 默认只跑**一个** GoogleTest 目标，它不等价于 `xmake test`（后者跑 test group 里的
全部目标）。脚本侧回归不是 GoogleTest 目标，因此以 `--suite` 命名，依赖与成功判据由
`--list-suites` 打印出来。

需要更精细控制时，可以直接使用 XMake：

```bash
xmake l targets                    # 查看所有可用 target
xmake b TargetName                 # 构建 target
xmake run TargetName               # 运行 target
xmake project -k compile_commands  # 刷新 compile_commands.json
xmake ya-shader                    # 重新生成 shader C++ 头文件
```

`Engine/Shader/*/Generated/` 下的生成头应视为构建产物。需要修改 shader-facing 类型时，应修改 Slang 源文件或生成脚本，不要手动编辑生成文件。

## 项目结构

```text
Engine/Source/Core/       核心系统、数学、日志、反射、脚本
Engine/Source/Render/     渲染抽象、材质、pipeline、RHI
Engine/Source/Platform/   平台渲染与窗口后端
Engine/Source/ECS/        EnTT 组件与系统
Engine/Source/Resource/   asset 加载、handle、metadata、dirty queue
Engine/Source/Editor/     ImGui 编辑器层
Engine/Source/Runtime/    app 入口与 runtime 编排
Engine/Source/Scene/      场景图与节点层级
Engine/Shader/            Slang 源码与生成头
Engine/Test/              GoogleTest 目标（以及需要设备的集成套件）
Script/                   Python 工作流：ya_cli 命令、ya_tools 服务、automation 探针
Example/                  可运行示例
```

## 开发说明

- XMake 是唯一支持的构建系统；`./ya` 是唯一工作流入口。
- Python 跑在声明的解释器上（uv + `.python-version`），第三方包来自 `uv.lock`，不来自
  当前 shell 恰好装了什么。
- 提交前 `./ya lint`，落 main 前 `./ya ci`：两者共用同一张检查表。
- 默认引擎目标是 `ya`；可运行入口通常是 `Example/` 下的示例目标。
- Shader-facing C++ 类型由 Slang 源文件生成；Slang 是引擎唯一的 shader 语言。
- 当前主要开发 Vulkan 后端。

## License

YA Engine 使用 [MIT License](../LICENSE)。

# GLSL 打包期烘焙方案（575/584/587）

状态：**暂缓，不实施**（2026-12-11 用户决定）。纯运行时继续由 Slang 现译 GLSL。

## 0. 决定（2026-12-11）

- 现在不做打包期烘焙，也不做 Web/手游兼容：这两块还没有规划。`575`/`584` 台账保持
  pending，等打包与 web/手游口径确定后再评估。
- 纯运行时路径就是今天 main 的路径：`Slang → SPIR-V → glslgen::generate → GLSL`，
  在 GL 管线创建时现译；不生成单体头，不预烘产物。热重载走 `ShaderStorage` 的
  generation + 惰性重建，已有用例。
- 165 落地的 SPIR-V 磁盘缓存是**可选加速**，不是运行时前提：未命中时仍从 Slang 源
  现编；它不是本方案的 GLSL 烘焙。
- 若未来启动烘焙，已确认两条载体决定：每程序数据文件 + index（不生成单体头）；
  烘焙根默认路径构建期写死。
- 以下设计保留备查，不代表当前排期。

## 1. 目标

打包产物在 GL/GLES/Web 上不需要 `spirv-cross`、Slang 或开发机工具链，就能拿到每个 GL
程序所需的 GLSL 与反射。编辑器与桌面运行时**不变**：仍然 `Slang → SPIR-V → GLSL`
运行时生成、支持热重载（P4 修订，2026-11-30）。

非目标：

- 不做生成期单体头。历史上的 `ShaderGLSL.generated.h`（约 4.3 万行 / 1.3 MB）不复活。
- 不恢复 `slang_glsl_gen.py`。烘焙复用今天唯一的 C++ 实现 `glslgen::generate`，
  不引入第二套翻译链。
- 不在本批做 wasm 构建与 Web 首三角；那条线仍受 wasm 环境阻塞（C 档）。本批交付
  烘焙链、排列轴与桌面 GL 的消费缝，Web 只消费同一份产物。

## 2. 源与产物的边界（先回答“要不要维护两套 shader”）

不维护两套 shader 源。只有一棵 `Engine/Shader/Slang/**`：

- Forward / Deferred 是同一批 Slang 源上的入口与 define 组合，不是两份源码。
- GL compatible 档**只跑 Forward**（2026-11-30 裁决）。Deferred / compute / SSBO /
  storage image 由 `glslgen` 具名拒绝，根本不会进入 GL 烘焙集，也不会为 GL 保留
  deferred 变体。
- Vulkan 不消费烘焙产物：它的程序来源仍是 SPIR-V。烘焙只是 GL 打包期的一条产物路径，
  不是新的 shader 权威。

因此“两条贯穿管线”在烘焙里不是两套程序：**烘焙集 = GL 实际声明的 effective desc**，
与编辑器里 GL 运行时生成的 desc 完全同源。

## 3. 产物形态：一程序一文件，不生成单体头

一次真实 GL 运行（HelloMaterial，30 帧）记录到 39 个唯一 desc，其中带 `YA_GL` 标记的
effective GL 程序 **29 个**；另外 10 个是 preload / Vulkan / compute 的裸 desc，不属于
GL 烘焙集。这给出了第一批烘焙规模的实测上界。

产物是**数据文件**，不是被 include 的 C++ 头：

```text
Engine/Intermediate/ShaderBake/<bakeId>/
  index.tsv                       # 一行一个程序：key → 文件、方言、版本、源哈希、校验状态
  desktop/330/<hash>.vert.glsl    # 一个 stage 一个文件
  desktop/330/<hash>.frag.glsl
  desktop/330/<hash>.reflect.json # 该程序的 buffers/textures/push 反射
  es/300/<hash>.vert.glsl
  es/300/<hash>.frag.glsl
  es/300/<hash>.reflect.json
```

- `<hash>` 是 canonical key 的 64 位哈希，只用于文件名；完整 key 在 `index.tsv`。
- 每个程序 3 个文件（VERT/FRAG/反射）；一个 stage 一个文件，不是一 shader 一个大字符串。
- 运行时按 key 惰性读取，读过的 source/reflection 在 GL 设备内按 key 缓存。
- 没有任何 include 点会解析全部程序；新增/修改一个 shader 只改它自己的文件。

被否掉的形态：

| 形态 | 否决理由 |
| --- | --- |
| 单个生成头（历史实现） | 43k 行 / 1.3 MB；任何 include 都解析全部程序；diff 不可读 |
| 每 shader 一个头 | 比单体好，但 include 成本仍在；排列组合让“选哪个头”变成新的查表层 |
| 每程序一个 `.cpp` TU | 无头文件爆炸，但把数据变成编译单元，全量构建与二进制体积都随排列增长 |
| **每程序一组数据文件（推荐）** | 零编译成本、粒度最细、可 diff、可打包进 VFS、wasm 同样只读文件 |

如果以后必须编译进二进制，可从同一份 index 生成“每程序一个 `.cpp`”，消费缝不变；
本方案不先做这件事。

## 4. 身份：一个 canonical key，轴只负责枚举

- **查表 key 就是 `ShaderDesc::cacheKey()` + 方言**。`cacheKey()` 已经包含源入口与
  defines，是今天唯一实现；烘焙工具从清单重建 desc 后必须满足
  `desc.cacheKey() == 清单里的 key`（165 的预编译驱动已有同样检查）。
- 为了让“同一组 define、不同书写顺序”不产生两份产物，`cacheKey()` 的 define 段改为
  **按 name 排序、统一渲染为 `name=value` / `name`**；原始 define 字符串仍原样交给编译器。
  这是一次性的 shader 磁盘缓存 key 失效（重新编译即可），换来一个可复现的规范键。
- 方言是 key 的第二维：`desktop` / `es`。版本**不进 key**：产物记录自己声明的最低可用
  版本，运行时按 `#version <= 设备版本` 接受（与现有 `glslSourceRefusal` 同一条规则）。
- `programKeyOf` 里的模块哈希、`translator:` 版本继续只服务开发期运行时缓存；打包查表
  不需要它们，也不复制它们。

### 排列轴声明（584）

`Engine/Shader/ShaderPermutationAxes.json` 只解决“同一 shader 要烘几份”，不参与 key：

```json
{
  "axes": [
    { "define": "ENABLE_SKINNING", "values": ["0", "1"], "explicitZero": false,
      "because": "蒙皮材质传 1，静态材质不传；GL 侧另有 YA_SKINNING_TEXTURE 1" },
    { "define": "YA_INDEXED_TEXTURE_PROFILE", "values": ["1", "2"], "explicitZero": true,
      "because": "Literal1/Literal16 由 descriptor 预算选档" }
  ],
  "constants": ["SKINNING_SET_INDEX", "SAMPLE_COUNT"]
}
```

规则：

1. **每个出现在 GL effective desc 里的 define 必须被分类**：轴（有 `values`）或常量
   （进 `constants`，并写 `because`）。未分类即烘焙失败并点名。这替代“靠人记得加轴”。
2. 轴是否参与某个 shader，由烘焙工具在**该 shader 的源码闭包**（入口 + include/import）
   里找 define 名决定；找不到就不展开。
3. 解析同时接受 `NAME value` 与 `NAME=value` 两种写法（今天的清单里两种都存在）。
4. OFF 的表示按 `explicitZero`：true 写 `0`，false 表示不传该 define。
5. 不把 `SKINNING_SET_INDEX` 这类数值 define 变成轴：值变了代码形状不变，枚举它只会把
   调用点的数字抄进烘焙表。

## 5. 烘焙工具（575）

新增 `Engine/Programs/ShaderBake`，`ShaderBake` 程序链接 `ya-shader-slang` +
`ya-shader-glslgen`（**只在开发/打包机**）：

```bash
ShaderBake --manifest gl-run.jsonl[,more.jsonl...] \
           --axes Engine/Shader/ShaderPermutationAxes.json \
           --shader-root Engine/Shader/Slang \
           --out Engine/Intermediate/ShaderBake/current \
           [--glslang <glslangValidator>]
```

步骤：

1. 读清单（165 的 `YA_SHADER_MANIFEST` 格式），只保留 defines 里带 `YA_GL` 的 effective
   desc；裸 preload / Vulkan / compute desc 跳过并计数。
2. 重建 desc，校验 canonical key；展开该 shader 参与的轴组合。
3. 每组 combo：`ShaderDesc`（规范 define）→ SlangProcessor 编译出 SPIR-V → 对
   desktop / es 两个方言调用同一个 `glslgen::generate`。
4. 版本：desktop 在 330..410 阶梯上，用 `glslangValidator`（传 `VersionValidator`）选
   最低可编译版本；ES 固定 300。没有校验器时按声明版本烘，但 index 记
   `validated=0`，打包门禁拒绝。
5. 每个成功程序写 `vert.glsl`、`frag.glsl`、`reflect.json`；拒答（SSBO、storage image、
   push member 等）按现有 `EFailureCode` 具名进 index 的 `refused` 区，不静默丢。
6. 输出 `index.tsv`（排序稳定）与 `bake.json`（toolchain 版本、axes 文件哈希、清单哈希、
   两条方言的版本范围、每个 define 的分类结果）。

确定性：同一输入跑两次，index 与所有产物的逐字节哈希相同。运行时对齐判据：对每个
desktop 条目，用 min=max=该条目的版本来调 `glslgen::generate`，source 与 reflection
必须与该条目逐字节相同；ES 同理。

## 6. 运行时消费（587）

- 构建开关：`--ya_gl_source=runtime|baked`（默认 runtime）。编译定义二选一：
  `YA_GL_SOURCE_FROM_RUNTIME_GEN=1` / `YA_GL_SOURCE_FROM_REGISTRY=1`。
  baked 构建的 `ya-rhi-gl` **不依赖** `ya-shader-glslgen`；lint 断言依赖图里没有它
  （wasm 图同一条规则，等 wasm 线接入时复用）。
- `GLProgramSource` 仍是唯一程序来源缝（`GLPipeline.h` 已写明）。新增
  `GLBakedSourceRegistry`：启动时读一次 index，按 key 惰性读文件并缓存。
  `sourceFromDesc` 在 registry 模式下只查表：
  - 命中：填 `GLProgramSource` + 反射表；`#version` 用条目记录值，由现有
    `glslSourceRefusal` 对设备做方言/版本检查。
  - 未命中：具名失败，列出 canonical key、bakeId、index 里有哪些 dialect；**不回退到
    运行时翻译**（打包端没有翻译器，回退只会变成只在开发机成立的行为）。
- 烘焙根目录从 `RenderCreateInfo` 新增的 `shaderBakeRoot` 传入（空 = runtime 模式）。
  只由 GL baked 构建消费，其他后端忽略；host/打包脚本负责把它指向包内位点。
- 编辑器/运行时（runtime 模式）完全不走这条路径，热重载、`ShaderStorage`、
  `slang_gen_header` 都不变。

### 覆盖检查（原 587 的“每个声明入口都烘”）

打包门禁对一个场景矩阵各录一份 `YA_SHADER_MANIFEST`，取 `YA_GL` effective desc 并集，
逐 key 查 bake index；缺任何一个即失败并列出该场景。baked 构建跑同一场景时，任何
“未命中”也会在管线创建时具名报错。这样“声明入口”由真实运行定义，不靠手写列表。

## 7. 验收（未来启动时使用）

```bash
# 1. 两次烘焙逐字节相同
ShaderBake ... --out /tmp/bakeA && ShaderBake ... --out /tmp/bakeB
diff -r /tmp/bakeA /tmp/bakeB                      # 无输出

# 2. 产物与运行时生成同实现
./ya test --target ya --filter '*ShaderBake*'      # 含 source/reflection 逐字节对账

# 3. 桌面 GL baked 构建跑真实场景
./ya cfg --ya_gl_source=baked ... && ./ya b ya-game-runtime
./ya run Example/HelloMaterial/HelloMaterial.yaproject -- \
  --render-api opengl --exit-after-frame=120 --log-level=warn
# exit 0；日志出现 "GL source: registry (bakeId=..., programs=...)"；无 "translated"

# 4. 与 runtime 生成同场景截图比对
#   同一设备、同一场景：GL runtime 截图 vs GL baked 截图，逐像素/mae 判据同 C 线配方
```

变异自查（必须各红一次）：

- 从 axes JSON 删掉一个实际读到的轴 → 工具报“define 未分类”或轴完整性失败；
- 改产物里一个字节 → 第 2 步逐字节对账失败；
- 从 index 删掉一个被场景请求的程序 → 覆盖检查或 baked 运行具名失败；
- 给清单加一个未烘焙的 effective desc → 覆盖检查失败。

## 8. 批次与文件（未来启动时使用）

| 批次 | 内容 | 主要文件 |
| --- | --- | --- |
| 584 | 规范 define key；axes JSON 与分类/完整性检查；清单→combo 展开 | `RenderDefines.h`（cacheKey）、`ShaderPermutationAxes.json`、`ShaderBake` 的轴解析与测试 |
| 575 | 烘焙工具本体：SPIR-V→GLSL（两方言）、反射落盘、版本阶梯、确定性 | `Engine/Programs/ShaderBake/**`、`ShaderGLSL` 复用（不改 generate） |
| 587 | GL baked 消费缝、构建开关、依赖 lint、覆盖门禁 | `GLPipeline.*`、`GLBakedSourceRegistry.*`、`Backend/xmake.lua`、`Script/ya_tools` 覆盖检查 |

依赖顺序：584 → 575 → 587。Web 首三角不在本批；本批产物与消费缝是它的前置。

## 9. 未来启动时仍需决定

1. **产物载体**：已确认每程序数据文件 + index（不生成单体头）。
2. **烘焙根入口**：已确认构建期写死默认目录；具体路径在启动时再定。
3. **桌面版本策略**：未决定（最低可编译版本 / 330 与 410 各一份 / 全阶梯）。
4. **范围**：未决定；Web/手游兼容本身还没有规划，不能先按本方案开工。

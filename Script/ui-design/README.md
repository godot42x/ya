# ui-design

设计稿工具，**与引擎解耦**：只吃组件与主题，只吐静态 HTML。任何项目都能用；把它接到某个运行时
（例如 YA 的 `.yaui`）是**适配层**的事，不在这个目录。

## 规则（多半来自 opencut 的 ui-design skill，已被实践验证）

1. **design first**：界面没稿子之前不写实现代码；改外观也先改稿。
2. **设计系统是静态的**：构建产物 HTML **不含 JavaScript**，构建期检查，混进来就失败。
3. **只提交源**：`pages/` 是构建产物，已 gitignore。（与仓库"生成物不进历史"同源。）
4. **页面是文档，不是 UI**：浅色纸面、深色正文；只有 mock-up 用产品主题。
5. **对齐比较对象**：同一行里的 mock-up 共享轨道，说明文字在框外。
6. **每个设计步骤停下来让人 review**，报告给可点链接。

## 结构

```
runtime.tsx      build-time JSX → HTML 字符串（无 React、无客户端运行时）
theme.ts         唯一手写视觉值：颜色 / 字阶 / 形状 / 间距
components.tsx   设计系统组件；页面在 mock-up 里只能用这些
system/pages/    页面源码（.tsx）
pages/           构建产物（gitignore）
```

## 构建

```bash
cd Script/ui-design && bun run build.tsx          # 全部页面
cd Script/ui-design && bun run build.tsx dialogue # 单页
```

零依赖：只用 bun 的 TSX 支持与我们自己的 `h()`，没有 node_modules。

## 与引擎的关系（下一步）

`adapters/ya-yaui/` 负责把**组件树**映射成 `.yaui.json`。它只认 `components.tsx` 里的组件，
组件表由引擎的 `UITypeRegistry` 导出——设计稿里出现表外组件应当构建失败，而不是悄悄近似。

# 基础域（CORE）

范围：日志、反射、通用值与文档、资产身份、**文件与平台封装**。
对应 target：`ya-foundation-core`（及它下面的平台原语）。
遵循规则与权限见 [README](../README.md)；依赖上界见 [system.md](../system.md) `SYS-DEP-02`。

---

## 条款

### CORE-IO-01 物理路径只出现在封装层内

- 状态：目标（批准 2026-11-27）
- 规则：读、写、探测、枚举、创建、删除、改名一律经 `VirtualFileSystem`。可以直接使用物理路径
  接口（`std::fstream`、stdio、`std::filesystem`、`stbi_*`、`assimp` 等）的只有四类：
  1. VFS 实现与其下的平台原语（`Core/System/VirtualFileSystem.*`、`Core/Os/File.cpp`）；
  2. 进程级输出（日志、trace、bench 工件、进程锁、实例登记）；
  3. 挂载点建立之前的模块引导（项目/插件/模块描述符）；
  4. 唯一的第三方编解码 owner，它先 `translatePath` 再把物理路径交给库。
  其余代码交给第三方库的必须是内存缓冲，而不是路径。
- 理由：路径可能是挂载拼写、相对工作根的路径或包内路径。任何绕过 `translatePath` 的调用都会让
  挂载点、相对根与包边界失效，而且失败是静默的——文件写到别处，没有断言。
- 验证：两层，缺一不可。
  1. 提交门禁（`commit-msg` → `ya_agent_commit_gate --staged`，约 0.2s）：只判本次**新增行**，
     命中物理路径接口即拒绝，豁免写在行上 `ya-lint: allow-vfs <原因>` 或 `// vfs-exempt: <原因>`。
     不跑任何套件，所以"已经跑过全量测试再提交"不会被重复收费。
  2. 全树扫描（`./ya lint --only vfs-file-io`）：owners 名单 + 只减不增的债务名单，
     用于存量收口与防止规则被删；探针类（`exists`）在这里只统计不判红。
- 偏差：见检查器 `BASELINE`。


### CORE-IO-02 读写接口只有一套，缺口补接口而不是绕开

- 状态：目标（批准 2026-11-27）
- 规则：文件的读、写、存在性、枚举、删除、改名都通过 `VirtualFileSystem` 的同一组方法完成
  （`loadFileToMemory`、`readFileToString`、`saveToFile`、`isFileExists`、`isDirectoryExists`、
  `translatePath`、`toVfsPath`）。缺少的操作补进这组接口，不在调用点自行访问文件系统。
  第三方库只吃内存的用法优先（解码用 `*_from_memory`，编码用 `*_to_mem`，导入器走内存流）。
- 理由：两套读写路径会出现两份关于"路径是什么"的解释，挂载与包边界只在一套里成立；同时让
  "能不能写盘" 无法在权限层收口（只读挂载、打包运行）。
- 验证：`./ya lint --only vfs-file-io`；新增能力时 review 检查是否绕过接口
- 偏差：
  - 接口缺口，尚未补齐：目录枚举、删除、改名、创建目录、大文件流式读。
    在这些补齐之前，调用方的临时做法只允许留在债务名单里，不能扩散。
  - `ImageFileWriter`：当前的 stb 编码库只有文件名 API，因而成为唯一的编码 owner；
    换用带 `*_to_mem` 的版本后应删除这个 owner，只走内存。

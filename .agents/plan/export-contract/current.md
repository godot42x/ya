# 符号导出契约 当前状态

更新：2026-11-29

## 现在

E1–E4 全部落地（main，`recover/55`）：

- E1：`YA_API_EXPORT` 在 POSIX 上落成 `visibility("default")`，core 先翻隐藏并补标注（导出表 742→569）。
- E2/E3：隐藏标志收进 `ya_std_module()`（非 Windows、非 monolith）；rhi 与 rhi 后端、render、gui、ecs、scene、resource、runtime 七目标、game-runtime/editor 全部翻默认隐藏，按消费侧链接错误补标注；`gui-host` 自备 `STB.cpp`，不再蹭 backend-common 泄漏的第三方符号。
- E4：`Script/ya_tools/checks/check_export_contract.py` 与 39 份镜像 allowlist，双向比对（多导/少导都报），注册为 lint 行 `export-contract`（含 `--self-test`）。
- 实测：core 569 未变，rhi 571→505，39 个镜像全部与表一致；默认配置 2210/2206 过（4 条既有跳过）、windowed 26、present 7；GL-only 2209/2206 过（3 跳过）、windowed 26、present 6。

## 已知限制

- 门禁只扫 `build/*/*/release` 的 `libya-*.dylib`；改名或删除 target 后遗留的旧产物会以 `no table` 判红，先删旧产物再判，不要改表。
- 第三方静态包（Jolt、spirv-cross、stb、tinygltf）的符号只计数、不判红；要消除得让这些包以 hidden 可见性构建，未做。
- Windows 未实机（本机不可构建），`dllexport`/`dllimport` 路径只有代码审查。

## 下一步

无。新模块只要调用 `ya_std_module()` 就自动进入契约；新增或删除公开符号会被门禁要求同步 allowlist，`--update` 的 diff 必须人工读。
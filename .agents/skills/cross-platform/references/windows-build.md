# Windows 构建环境与 ACL 污染

## 本机环境

- VS 2022 Professional + MSVC 14.44；clang-cl 在 `C:\Program Files\LLVM\bin`
- xmake 3.0.2；VulkanSDK 1.4.321.1
- Python 环境用外部 venv（`UV_PROJECT_ENVIRONMENT` 指向它）；仓库内 `.venv` 曾被代码沙箱污染
- 走 `./ya` 时需要 `YA_CHECKOUT_OWNER`；裸 `xmake b` 不受 owner 强制

## 代码沙箱 ACL 污染

某些 agent 沙箱工具会建本地组并在它操作过的目录上留完整性标签，
之后该目录下的子进程创建立即失败，表现为“随机”的 Permission denied。

**判据是交叉复制**：同一份内容换到未污染目录即正常——内容无关，位置决定。
只有被那些工具碰过的树带标签，所以是逐路径写入，不是全局策略。

**定位**：`icacls <path>` 看 Mandatory Label 是 Low 还是 Medium。

**修法**：去掉 Everyone 的拒绝 ACE、去掉那个本地组、恢复继承、
把完整性级别设回 Medium 并递归应用到子树。残留的只读 ACE 无害。

症状与项目代码无关的一个决定性证据：报错发生在用管道句柄建子进程的路径上
（例如 `os.vrunv` 报 Permission denied、`find_tool` 返回 nil）。

## xmake 状态损坏

删掉 `build/.gens/<target>` 会让 xmake 状态损坏（C1083 unity_xxx.cpp 缺失）。
正确做法是同时删 `build/.deps/<target>` 与 `build/.objs/<target>` 再构建。

## 构建前确认没有残留进程占用 DLL

残留的 `ya-runtime` 会让 clean 报 Permission denied 而失败。
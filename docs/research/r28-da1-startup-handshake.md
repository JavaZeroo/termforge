# DA1 启动握手与应用回复

正式 Qt 工程包在收到应用的 DA1 后没有写回设备属性。本实验检验在宿主已将属性写入输入管道时，固定 ConPTY 如何交付回复。Windows 11 x64 26100.9711，TermForge 基线 `945bf76`，两组均用 `1.25.260930003-termforge.6`、91×25、创建标志 `0x18`、正式创建接口和相同二进制。DLL 与 OpenConsole 的 SHA-256 与前次 Qt 工程包完全相同。[Qt 与原版记录](data/r28-primary-device-attributes.json) · [固定微软源码身份](../../third_party/conpty/source-revision.json)

## 两个新会话

独立子进程设置 UTF-8 代码页、VT 输入和输出，写出 `TF-DA1-CHILD-READY`，然后用 `ReadConsoleW` 等待门字符 `G`。宿主在收到这个标记后才写入门字符。子进程随后定位到 (3,7)，写 `CSI c` 和 `CSI 6n`，读取直到 CPR 的末尾 `R`，再在 (4,8) 重复。宿主每次在输出管道内看到完整请求后写入 35 字节的原版属性回复，紧接该位置 6 字节的 CPR。测试程序记录 `WriteFile` 实际完成的字节和真实子进程独立读回的字节。[探针源码](../../experiments/conpty/da1_handshake_probe.cpp) · [原版属性序列](../../research/ui/fixtures/2026-11-27-device-queries.json)

| 宿主在应用发起任何查询之前写入 | 子进程读到的门字符 | 第一次收到 | 第二次收到 |
|---|---|---|---|
| 仅 `G`，保持启动静默 | `47` | `CSI 3;7R`，6 B | DA1 + `CSI 4;8R`，41 B |
| 启动 DA1 回复 + `G`，受控机制对照 | `47` | DA1 + `CSI 3;7R`，41 B | DA1 + `CSI 4;8R`，41 B |

两会话从启动到退出的子进程及 ConPTY 输出逐字节相同。两次真实子进程自然退出 0，各自的 Session Job 活动数归零，无强制终止进程或取消读取。外层监督 Job 统计 6 个进程，活动数、强制终止数均为 0。本机 MinGW GCC 16.2.0 编译了独立诊断宿主与子进程，实际 ConPTY 则使用工程包中由 MSVC 构建的原文件。诊断用属性回复仅用于识别交付路径。[原始往返字节、程序摘要与回收](data/r28-da1-startup-handshake.json)

## 源码中的两个接收方

- `VtIo::StartIfNeeded` 写启动 DA1 后继续发 `?1004h` 和 `?9001h`。仅当设置 `PSEUDOCONSOLE_INHERIT_CURSOR` 时才在释放 console lock 后执行 `WaitUntilDA1(1000)`。正式创建标志没有这一位，子进程可以在宿主尚未回答启动 DA1 时到达 READY。[微软固定版 VtIo](https://github.com/microsoft/terminal/blob/dc8ae365847d41f62d1ebca93815bb00959bc12f/src/host/VtIo.cpp#L191)
- `InputStateMachineEngine` 的宿主属性缓存初值为 0。收到第一条 `CSI ?…c` 时填入属性、设置哨兵、通知等待方并返回已消费。这个判断只看缓存，实际是否存在等待方没有参与判断。后续同类回复可透传。两组的门字符均单独到达；启动静默组丢失的恰是应用首次回复中的那 35 个字节。[微软固定版输入分派](https://github.com/microsoft/terminal/blob/dc8ae365847d41f62d1ebca93815bb00959bc12f/src/terminal/parser/InputStateMachineEngine.cpp#L492)
- 应用写出的 `CSI c` 经过输出解析器并调用 `DeviceAttributes()`，ConPTY 模式下 `ConhostInternalGetSet::ReturnResponse` 会提前返回。终端宿主负责实际回复。固定版将原始公有请求转到 Qt，而协议流中的启动 DA1 与应用 DA1 字节相同。[应用请求的输出分派](https://github.com/microsoft/terminal/blob/dc8ae365847d41f62d1ebca93815bb00959bc12f/src/terminal/parser/OutputStateMachineEngine.cpp#L518) · [ConPTY 本地应答边界](https://github.com/microsoft/terminal/blob/dc8ae365847d41f62d1ebca93815bb00959bc12f/src/host/outputStream.cpp#L50)

## 待确认方案

建议在创建正式会话时显式约定“启动 DA1 静默，应用 DA1 由宿主答复”。ConPTY 保留现有启动字节、焦点和 Win32 输入订阅。对真正经过应用输出分派的 DA1，在原始请求后追加一条带本会话标识的有序事件；启动代码单独写出的 DA1 不会产生这个事件。Qt 在事件位置将答复排入与 DSR、CPR 共用的写队列。输入端按创建时的约定关闭针对本会话的启动首报截获。现有焦点查询提供同序记录及会话标识机制，当前包的记录类型和输入端尚未表达 DA1 的这两项语义。[现有固定源码修订](../../experiments/conpty/upstream/r29-native-map.patch) · [Qt 队列和焦点事件](../../src/qt/terminal_session.hpp)

这个约定须在宿主和随包 ConPTY 双方显式支持，公有设备属性列表另待确认。采用前要覆盖拆写、重复应用查询、与 CPR/DSR 混排和普通应用输出伪装成元数据的反例。传统 Win32 输入及调用方原有继承光标握手按原配置复验。此次实测覆盖无参数 `CSI c`、VT 模式真实接收端；其他查询形式及上述拟议接口均未验收。Vim 原 MSYS DLL 的编辑中缩放仍按 #28 原合同验证。

## 复验入口

配置 Windows x64 的 `TERMFORGE_CONPTY_SOURCE_BUILD=ON` 和已准备好的绝对 `TERMFORGE_CONPTY_BACKEND_DIR`，显式构建 `conpty_da1_handshake_probe`。新建空输出目录，执行 `python src/qt/run_smoke.py <probe.exe> <输出目录>`。共用脚本在放行宿主前将其置于外层 Job。观察结果分别保存在 `silent/`、`answered/` 的 `transport.hex`（输出全流）、`host-writes.hex`（实际写入的三个阶段）、`child.hex`（三行实际读回）。探针退出 0 表示两组已完整采集。表中的应用差异由各阶段原始字节判定。

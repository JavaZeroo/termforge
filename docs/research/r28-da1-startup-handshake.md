# DA1 启动握手与应用回复

修订前的 Qt 工程包在收到应用的 DA1 后没有写回设备属性。本实验检验在宿主已将属性写入输入管道时，固定 ConPTY 如何交付回复。Windows 11 x64 26100.9711，TermForge 基线 `945bf76`，两组均用 `1.25.260930003-termforge.6`、91×25、创建标志 `0x18`、正式创建接口和相同二进制。DLL 与 OpenConsole 的 SHA-256 与前次 Qt 工程包完全相同。[Qt 与原版记录](data/r28-primary-device-attributes.json) · [固定微软源码身份](../../third_party/conpty/source-revision.json)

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

## 固定 Qt 入口的有序回复

按 [ADR-0007](../adr/0007-bundled-microsoft-conpty.md)，`ConptyCreatePseudoConsoleWithOrderedQueries` 在启动时传入会话标识。Qt 保留启动静默。应用请求经过 `DeviceAttributes()` 时，ConPTY 在输出中紧接公有请求写一条 `OSC 633;TermForgeQuery;1;<会话标识>;A ST`。会话标识用 32 个十六进制字符表示。Qt 只处理属于本会话的有序事件，在该位置把应用回复放进与 DSR、CPR 和焦点查询共用的写队列。输入端在此创建路径上不再等待或截取首条 DA1。普通对照入口、继承光标的启动握手和独立核心 strict 回放不套用这项约定。

两次全新 WindTerm 2.7.0 会话对 `CSI c`、`CSI 0c` 和 `ESC Z` 都回复 `ESC[?65;1;2;6;9;15;16;18;21;22;28;29c`。这 35 个字节描述兼容回复，完整扩展能力按[实际支持表](../../experiments/core/README.md)另核。非零参数和多参数两个反例没有属性回复，但原版光标前进。首版有序回复只核对这两例的静默，后续补上正文与光标检查。[原版八阶段的请求与回复](../../research/ui/fixtures/2026-12-26-primary-device-attributes.json)

[首次正式 Windows 验证](https://github.com/JavaZeroo/termforge/actions/runs/51981697309/job/160719423071)用六个正例、两个反例、拆成两次写入的查询和一个会话标识不符的记录，检查九条应用事件、启动序列、混合回复的宿主实写和独立子进程读回。测试入口为 `qt_primary_device_attributes`。[接收端断言](../../src/qt/focus_comparison.hpp) · [固定源码修订](../../experiments/conpty/upstream/r29-native-map.patch) · [会话队列](../../src/qt/terminal_session.hpp)

## 非规范参数的原文与光标

另开四个 WindTerm 2.7.0 默认会话，每组各两次。91×25 回环 Telnet，在指定行首写入 `TFnn|`、待测请求和 CPR 查询，收到回复后再写 `|Z`。单独读取 `lineText` 和 `selectLine` 的 `selectionText`。在[20 种写法](../../research/ui/fixtures/2026-12-27-device-attribute-forms.json)里，合法的 `CSI c`、`CSI 0c`、`CSI >0c` 返回对应属性。含多余零、非零参数、空字段、分号或冒号的其余样本均成为正文，包括原始 ESC，每个字节占一列。原版没有发送属性，光标回复位于该序列之后。再以[8 个请求](../../research/ui/fixtures/2026-12-27-unsupported-da1.json)各做整段与逐字节写入，两个会话共用相同的固定预期。

从 `termforge.16` 起，ConPTY 和 C++ recovery 共用[有界判定](../../experiments/core/device_attributes.hpp)，按输入拼写区分 `0` 和 `00`。原生缓冲区与 Qt 均直接把符合条件的字节写入正文，禁止将其作为新控制串递归执行。该处理仅限七位 CSI、可选的 `>`、数字和字段分隔符以及结尾 `c`，最多 34 字节、16 个字段，每个十进制值最多 99999。其他前缀、越界和中断继续按各自的解析策略处理，没有假定原版对这些输入的行为。离线 strict 回放没有切换合同。

[正式对照入口](../../src/qt/attribute_comparison.hpp)逐行核对原生网格、核心正文、Qt 绘制页和真实子进程收到的字节。三击按原有鼠标策略选取不含换行的正文。向下一行行首拖选则核对硬换行，原版脚本 API 的 LF 对应 Windows 复制文本的 CRLF，行内 ESC 保留。这里只验证字符和范围，没有以 ESC 的字形判定像素相等。

[正式 Qt 和固定 ConPTY 的联合验证](https://github.com/JavaZeroo/termforge/actions/runs/52059915109/job/160970375886)使用 `termforge.17`。20 个拼写样本和 8 种请求的整段、逐字节两轮均通过，真实进程的首次应用查询也在同一构建验证。启动时的后端握手和应用回复分别检查。返回的扩展编号只说明固定兼容字节，支持范围见[应用和输入矩阵](r28-application-matrix.md)。

## 复验入口

配置 Windows x64 的 `TERMFORGE_CONPTY_SOURCE_BUILD=ON` 和已准备好的绝对 `TERMFORGE_CONPTY_BACKEND_DIR`，显式构建 `conpty_da1_handshake_probe`。新建空输出目录，执行 `python src/qt/run_smoke.py <probe.exe> <输出目录>`。共用脚本在放行宿主前将其置于外层 Job。观察结果分别保存在 `silent/`、`answered/` 的 `transport.hex`（输出全流）、`host-writes.hex`（实际写入的三个阶段）、`child.hex`（三行实际读回）。探针退出 0 表示两组已完整采集。表中的应用差异由各阶段原始字节判定。

# 组合标记的 Win32 文字读回与光标（#30）

实测环境为 Windows x64 10.0.26100、91×60 网格、固定 Microsoft 源码修订 `1.25.260930003-termforge.6`。DLL SHA-256 为 `9b0144f092895303d46e817b103e39a7d26ba98418dfb90b037c1955e907e2a6`，OpenConsole 为 `69b4ef280792462cfa41d4931145cc056a8c0cc5d1782d8ee67b83cabb1cd079`。

子进程清屏并归位，写入 `e` 或 `界`、1/17/4096 枚 U+0301、后缀 `X`。4097 条件在 4096 枚后另加一枚 U+0327。分别一次 `WriteConsoleW`（UTF-16）、一次 `WriteFile`（UTF-8），或把底字、标记前缀、最后一枚标记和后缀拆成独立调用。输出启用 VT。子进程先发 DSR 6n 并读到回复，才调用 `GetConsoleScreenBufferInfo`、`ReadConsoleOutputW` 和 `ReadConsoleOutputCharacterW`。两种读函数分别从原点请求三个格，再从第 1 至 5 列逐格请求一个。字符流读函数另从原点请求标记数加 6 个单元。原始记录保留每次返回的 WCHAR、顺序、数量及矩形读回的属性。[原生探针](../../experiments/conpty/mark_readback_probe.hpp)

## 固定后端的观察

每个 flags 值分别运行两次，每次 32 条。每次均启动新的固定 ConPTY 和受控子进程，所有 Job 正常归零。下表的 CPR 来自原生子进程，主控用 `42afe17` 的 C++ Parser 处理实际 ConPTY 输出并发送回复。整写和拆写、两个写入 API 在全部观测字段上一致。

| 追加到 `e` / `界` 的标记数（后面还有 X） | 子进程 CPR，窄 / 宽 | 正式配置 0x18 的 CSBI，窄 / 宽 | 诊断配置 0x08 与 0x10 的 CSBI，窄 / 宽 |
| --- | --- | --- | --- |
| 1 | 1;3 / 1;4 | 1;4 / 1;5 | 1;3 / 1;4 |
| 17 | 1;3 / 1;4 | 1;20 / 1;21 | 1;3 / 1;4 |
| 4096 | 1;3 / 1;4 | 46;4 / 46;5 | 1;3 / 1;4 |
| 4097 | 1;4 / 1;5 | 46;5 / 46;6 | 1;3 / 1;4 |

* 使用 **0x18** 写 `e U+0301 X` 后，两种读函数一次读三格或逐格读取，都返回 `0065 0301 0058`。第二列可独立寻址并读到重音符，X 位于第三列。写 `界 U+0301 X` 后，矩形读回为 `754C/0107 754C/0207 0301/0007 0058/0007`。前两格分别保留宽字的首尾属性。字符流读函数独立读任一半格时返回 `0020`，从列 1 一次读前三格时只返回两个 WCHAR（`754C 0301`）。
* 使用 **0x08 或 0x10** 时，两个读函数返回的带标记 BMP 底字均为 `FFFD`，原来的宽字首尾属性仍在。这两个 flags 都没有为第 4097 枚预留续格。
* 第 4097 枚的输入从原点请求 4103 个单元时，0x18 按窄/宽底字分别返回 4103/4102 个 WCHAR。两者都含底字、4096 枚 U+0301、U+0327、X 及末尾空格。0x08/0x10 同位置只读到 FFFD、X 和余量空格。
* 本机每轮 32 行 TSV 的 SHA-256（含表头与 CRLF）为 0x18 `2fde75ac33bfeff5adc6016dccc8d321a40ef7c7de7bab06c4345ed3a64ed263`，0x08 和 0x10 均为 `264d56b75414d7c332b2fe65004a009253565a19321202847906daae9f10add1`。

另外用独立桌面运行 `7e9af04` 的原生 Qt 窗口两次。被动观察实际 Qt 管道的写入，在子进程读取相同位置回复。`e U+0301 X` 两端均为 `1;3`，Win32 CSBI 为 `1;4`。此工程包早于长标记存储修订，完整 TSV 的 SHA-256 为 `e5e215e8b2a6613ea21c78f18dd83ab3e5504212d7e850409e32f639b5d14987`。当前代码另有 `qt_native_mark_readback`，通过正式 SessionModel、已发送的 Qt 输入以及子进程原生 API 三端交叉检查。

正式 Windows Qt 构建随后在同一子进程同时采集了 32 组 `SessionModel` 的输入管道、子进程收到的 CPR、CSBI 和两个 Win32 读函数。前述 0x18 的 32 组原生差异全部复现，Qt 的最后一行保留了宽底字、4096 枚 U+0301、第 4097 枚 U+0327 及 X。该次以原生网格断言失败，子进程已正常退出，Job 活跃数为零。[完整基线日志](https://github.com/JavaZeroo/termforge/actions/runs/47049477647/job/144057461935)

修订版首轮 `termforge.7` 工程包在 Windows 11 重放相同三种旧配置。未开启新标志 0x40 时，0x08、0x10、0x18 各两轮的整份 TSV 与上述 .6 同标志记录逐字节相同。六次各有 4 个受监督进程自然结束，Job 活跃数归零。工程包对应补丁 `4525598cfa500253b583d64de774e8ddd6cf5b256402c3ca58772045f584719a`，OpenConsole `b4e6e6ddb9364b6e427e0a4d77de97c978877035bb983564da8c83f460ee0a30`，DLL `23dd5e48d5d3ab11914e2fd8cac051733e83fe0e649bd1d8c5c7dfd68ca78540`。[固定构建](https://github.com/JavaZeroo/termforge/actions/runs/47051619845)

正式修订 `f8b7e85` 开启 0x58 后，两写入 API 的整写和拆写均通过 32 组读回。另用九个各带 4096 枚标记的底字，从 8 列扩到 91 列，再经 61、91、8 列，每阶段均核对真实子进程 CPR、CSBI、原生底字和后缀位置，以及 Qt 的完整 UTF-8。独立的微软 TAEF 测试从原生 ROW 核对相邻宽字的完整 UTF-16、超过 32767 的偏移、正反列映射，以及覆写后的全行正文。[Windows Qt 验收](https://github.com/JavaZeroo/termforge/actions/runs/47051832039/job/144065413752) · [微软原生单测构建与运行身份](https://github.com/JavaZeroo/termforge/actions/runs/47051832039/artifacts/15693192779)

## Win32 调用方的合同

正式 Qt 的 `primary_checks` 已要求 `ReadConsoleOutputW` 在正确位置读出 BMP 底字 `中`、`e`，并核对核心保有完整组合标记；`qt_win32_resize_compat` 另外要求 `WriteConsoleW(W32EDGE)`、`WriteConsoleOutputW(Z)`、矩形读回、属性及 CSBIEX 在缩放后成立。[Qt 主屏检查](../../src/qt/terminal_modes_test.cpp) · [Win32 缩放检查](../../src/qt/resize_fixture.hpp)

旧 Alacritty 候选的 `--unicode-v1` 把四行场景作为一次 `WriteConsoleW`，其中 `e U+0301` 位于行末。其校验器具体要求这两个 WCHAR 出现在相邻原生格，另对非 BMP 规定了允许的两个历史投影。在跟随 `X` 的新对照中，若新网格第二列为 X，这一列的一个 `CHAR_INFO.Char.UnicodeChar` 无法同时返回 U+0301 和 X。正式 Qt 回归按格验证底字、宽格首尾属性、可寻址的后缀、续片占位及光标，并在 Qt 行中核对完整 UTF-8。旧候选的独立校验器保持原规则。[旧候选文字夹具](../../experiments/shell/text_client.cpp) · [旧候选投影断言](../../experiments/shell/unicode_checks.py)

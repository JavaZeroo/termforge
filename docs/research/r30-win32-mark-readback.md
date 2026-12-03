# 组合标记的 Win32 文字读回与光标（#30）

实测环境为 Windows x64 10.0.26100、91×60 网格、固定 Microsoft 源码修订 `1.25.260930003-termforge.6`。DLL SHA-256 为 `9b0144f092895303d46e817b103e39a7d26ba98418dfb90b037c1955e907e2a6`，OpenConsole 为 `69b4ef280792462cfa41d4931145cc056a8c0cc5d1782d8ee67b83cabb1cd079`。

子进程清屏并归位，写入 `e` 或 `界`、1/17/4096 枚 U+0301、后缀 `X`。4097 条件在 4096 枚后另加一枚 U+0327。分别一次 `WriteConsoleW`（UTF-16）、一次 `WriteFile`（UTF-8），或把底字、标记前缀、最后一枚标记和后缀拆成独立调用。输出启用 VT。子进程先发 DSR 6n 并读到回复，才调用 `GetConsoleScreenBufferInfo`、`ReadConsoleOutputW` 和 `ReadConsoleOutputCharacterW`。两种读函数分别从原点请求三个格，再从第 1 至 5 列逐格请求一个。字符流读函数另从原点请求标记数加 6 个单元。原始记录保留每次返回的 WCHAR、顺序、数量及矩形读回的属性。[原生探针](../../experiments/conpty/mark_readback_probe.hpp)

## 修订前的 `termforge.6`

每个 flags 值分别运行两次，每次 32 条。每次均启动新的固定 ConPTY 和受控子进程，所有 Job 正常归零。下表的 CPR 来自原生子进程，主控用 `42afe17` 的 C++ Parser 处理实际 ConPTY 输出并发送回复。整写和拆写、两个写入 API 在全部观测字段上一致。

| 追加到 `e` / `界` 的标记数（后面还有 X） | 子进程 CPR，窄 / 宽 | 当时正式配置 0x18 的 CSBI，窄 / 宽 | 诊断配置 0x08 与 0x10 的 CSBI，窄 / 宽 |
| --- | --- | --- | --- |
| 1 | 1;3 / 1;4 | 1;4 / 1;5 | 1;3 / 1;4 |
| 17 | 1;3 / 1;4 | 1;20 / 1;21 | 1;3 / 1;4 |
| 4096 | 1;3 / 1;4 | 46;4 / 46;5 | 1;3 / 1;4 |
| 4097 | 1;4 / 1;5 | 46;5 / 46;6 | 1;3 / 1;4 |

* 使用 **0x18** 写 `e U+0301 X` 后，两种读函数一次读三格或逐格读取，都返回 `0065 0301 0058`。第二列可独立寻址并读到重音符，X 位于第三列。写 `界 U+0301 X` 后，矩形读回为 `754C/0107 754C/0207 0301/0007 0058/0007`。前两格分别保留宽字的首尾属性。字符流读函数独立读任一半格时返回 `0020`，从列 1 一次读前三格时只返回两个 WCHAR（`754C 0301`）。
* 使用 **0x08 或 0x10** 时，两个读函数返回的带标记 BMP 底字均为 `FFFD`，原来的宽字首尾属性仍在。这两个 flags 都没有为第 4097 枚预留续格。
* 本机每轮 32 行 TSV 的 SHA-256（含表头与 CRLF）为 0x18 `2fde75ac33bfeff5adc6016dccc8d321a40ef7c7de7bab06c4345ed3a64ed263`，0x08 和 0x10 均为 `264d56b75414d7c332b2fe65004a009253565a19321202847906daae9f10add1`。

另外用独立桌面运行 `7e9af04` 的原生 Qt 窗口两次。被动观察实际 Qt 管道的写入，在子进程读取相同位置回复。`e U+0301 X` 两端均为 `1;3`，Win32 CSBI 为 `1;4`。此工程包早于长标记存储修订，完整 TSV 的 SHA-256 为 `e5e215e8b2a6613ea21c78f18dd83ab3e5504212d7e850409e32f639b5d14987`。当前代码另有 `qt_native_mark_readback`，通过正式 SessionModel、已发送的 Qt 输入以及子进程原生 API 三端交叉检查。

## Win32 调用方的合同

正式 Qt 的 `primary_checks` 已要求 `ReadConsoleOutputW` 在正确位置读出 BMP 底字 `中`、`e`，并核对核心保有完整组合标记；`qt_win32_resize_compat` 另外要求 `WriteConsoleW(W32EDGE)`、`WriteConsoleOutputW(Z)`、矩形读回、属性及 CSBIEX 在缩放后成立。[Qt 主屏检查](../../src/qt/terminal_modes_test.cpp) · [Win32 缩放检查](../../src/qt/resize_fixture.hpp)

旧 Alacritty 候选的 `--unicode-v1` 把四行场景作为一次 `WriteConsoleW`，其中 `e U+0301` 位于行末。其校验器具体要求这两个 WCHAR 出现在相邻原生格，另对非 BMP 规定了允许的两个历史投影。在跟随 `X` 的新对照中，若新网格第二列为 X，这一列的一个 `CHAR_INFO.Char.UnicodeChar` 无法同时返回 U+0301 和 X。正式 Qt 回归按格验证底字、宽格首尾属性、可寻址的后缀、续片占位及光标，并在 Qt 行中核对完整 UTF-8。旧候选的独立校验器保持原规则。[旧候选文字夹具](../../experiments/shell/text_client.cpp) · [旧候选投影断言](../../experiments/shell/unicode_checks.py)

## 正式 Qt 使用修订版 `termforge.7`

同一微软源码 `dc8ae365` 的修订给固定宿主增加可选 `0x40`。Qt 合并原有 Console 字宽位后以 `0x58` 创建。原生行按底字的物理列保有完整标量，应用的 UTF-8 和 UTF-16 两条写入路径都在原生网格布局发生时附着标记。在同一物理源行中，每格的 16 个保留名额与额外的 4080 个名额分别计数。已占用的格在重排时整体迁移。Win32 的单格 BMP 字符和宽格属性、原生光标和 Qt 发给应用的 CPR 分开核对。[固定源码补丁](../../experiments/conpty/upstream/r29-native-map.patch) · [共用容量](../../experiments/core/grapheme_capacity.hpp)

对照 `be17f32` 使用原 `.6`，32 组的 Win32 网格或 CSBI 全部与目标不符。同一夹具在 `0f27766` 的 `.7` 全部通过。程序收到的 CPR 与 CSBI 一致。带 1、17、4096 枚标记的底字随后写 X，窄、宽两种情况分别停在 `1;3`、`1;4`。第 4097 枚占一列，停在 `1;4`、`1;5`。每种情况都核对两个原生 API 的逐列读回、可寻址后缀、Qt 的完整源文字与 Job 自然回收。相同修订通过原六阶段 `--resize`、Win32 缩放读写、Ctrl 和固定尺寸 Vim。[修订前 32 组](https://github.com/JavaZeroo/termforge/actions/runs/47049477647/job/144057461935) · [修订后 32 组和兼容回归](https://github.com/JavaZeroo/termforge/actions/runs/47050107370/job/144059619355)

原版 WindTerm 2.7.0 的两次独立会话在 91→61→91 的四行历史样本中逐阶段返回 `25;3`、`25;5`、`25;5`、`25;5`、`25;6`。`42afe17` 的旧正式后端在恢复 91 列后，原生 CSBI 与子进程回复一同移至第 20 行。独立原生格读回将变化定位到旧 Console 字宽下每枚重音占一列，在扩宽时重排这些格会移动其后的光标。`0f27766` 的五次回复恢复原版坐标，同时验证历史正文、三击选择、跨续片 Find 和真实系统剪贴板。原版 Find 面板另会改变视口高度，其回复单列于夹具。[固定原版样本](../../research/ui/fixtures/2026-12-02-retained-marks-history.json) · [旧正式后端失败](https://github.com/JavaZeroo/termforge/actions/runs/46894777941) · [修订版的原版对照](https://github.com/JavaZeroo/termforge/actions/runs/47050107370/job/144059619355)

使用 `97de074` 的独立诊断工作流构建包含 `7855c6c` 原生实现的 `.7` 文件对。OpenConsole.exe 的 SHA-256 为 `b4e6e6ddb9364b6e427e0a4d77de97c978877035bb983564da8c83f460ee0a30`，conpty.dll 为 `23dd5e48d5d3ab11914e2fd8cac051733e83fe0e649bd1d8c5c7dfd68ca78540`。直接选用 `0x08`、`0x10`、`0x18`，各以新会话重复两轮 32 组。192 组输出的每个字节与上述 `.6` 对照一致，包含对长字符流的实际读取。六次 Job 各启动四个进程并自然回收至零。[诊断文件对及源码构建身份](https://github.com/JavaZeroo/termforge/actions/runs/47051619845/job/144064700367)

## 高密度重排的两种独立读取

`7855c6c` 的 `qt_dense_mark_reflow` 从 8 列开始。九个窄底字各占一个物理源行，每个底字带 4096 个 U+0301 和七个可寻址的 ASCII 数字。扩到 91 列将这些源行并为一行，缩到 61 列，再经 91 列回到 8 列，子进程在原光标处续写。五阶段真实 Qt 进程逐次检查每个原生格、Qt 九个底字的完整正文、Win32 游标和子进程收到的 CPR。本机用同源码独立原生宿主重复两次，CPR 与 CSBI 同为 `10;2`、`1;74`、`2;13`、`1;74`、`10;3`。[正式 Qt 密集重排](https://github.com/JavaZeroo/termforge/actions/runs/47051221564/job/144063344990) · [真实子进程验收](../../src/qt/dense_mark_comparison.hpp)

单格 Win32 读回只能观察物理位置和 BMP 底字。`f8b7e85` 在固定微软工程内运行 `ReflowTests::TermForgeDenseMarkedRowOffsets`，最后一个底字换成占两列的 `界`。重排后的原生行 `GetText()` 逐个 UTF-16 单元与源串一致，含 36864 个标记。正向和逆向偏移跨过 `0x7fff`、`0x8000`，宽底字的两格读到同一完整字形，后缀 X 单独可寻址。覆写第一个已被读过的底字后，再次核对缩短的原生整行及后续偏移。固定工程的 TAEF 选中这一项，构建、执行及 `Total=1, Passed=1, Failed=0` 验证通过。[微软原生单测运行](https://github.com/JavaZeroo/termforge/actions/runs/47051832039/job/144065413752)

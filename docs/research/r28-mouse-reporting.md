# 应用鼠标输入与 Win32 按钮状态

本节覆盖前台终端实时网格上的无修饰左键。在 WindTerm 2.7.0 中把光标移到 (1,12)，在第 3 行从第 7 列按下并移到第 10 列松开。每阶段最后输入一个 `|`，由独立 Telnet 对端收集字节。两轮 91×25 私有桌面窗口事件的结果一致。另在一次性 Windows runner 上使用系统指针，两轮均验证原版窗口确实在前台，且跨格移动时左键保持按下。[逐阶段字节及宿主身份](../../research/ui/fixtures/2026-12-02-mouse-reporting.json) · [原版系统鼠标](https://github.com/JavaZeroo/termforge/actions/runs/46855213105/job/143369889532)

| 应用请求 | WindTerm 对端 | TermForge 处理 |
| --- | --- | --- |
| 默认、跟踪关闭、全部关闭 | 只有分隔键 | 保留本地拖选 |
| 仅 `?1000h` | 旧格式 `CSI M` 按下与松开 | 保留本地拖选，旧格式待验 |
| `?1000h` 与 `?1006h` | `<0;7;3M`、`<3;10;3m` | 按下 `<0;7;3M`，左键松开 `<0;10;3m` |
| `?1002h` 与 `?1006h` | 跨格拖动额外产生 `<32;10;3m` | 按住移动为 `<32;10;3M`，松开后跨格悬停不发报告 |
| `?1003h` 与 `?1006h` | 松开后移动到 (13,3) 另得 `<35;13;3m` | 无按钮跨格移动为 `<35;13;3M` |

表中 SGR 字段均有 CSI 前缀。切换模式后的应用协议由自主核心记录，Qt 从窗口事件读取位置和按钮状态，经现有输入队列发送。固定 ConPTY 已有 `InputStateMachineEngine` 按子进程输入模式分发。VT 接收端启用 `ENABLE_VIRTUAL_TERMINAL_INPUT` 后读到了完整的 ASCII 序列；传统程序启用 `ENABLE_MOUSE_INPUT` 后，ConPTY 会对宿主请求 `?1003;1006h`，并将收到的 SGR 手势还原为三个 `MOUSE_EVENT_RECORD`。[固定微软源码](https://github.com/microsoft/terminal/blob/dc8ae365847d41f62d1ebca93815bb00959bc12f/src/terminal/parser/InputStateMachineEngine.cpp) · [Qt 事件与真实接收端](../../src/qt/mouse_reporting_test.cpp)

同一系统手势中，传统程序读到的零基位置为 (6,2)、(9,2)、(9,2)，事件标记依次为 0、`MOUSE_MOVED`、0，按钮状态为 1、1、0。将 WindTerm 的原样字节喂给同一 Win32 接收端时按钮状态为 1、0、0。用户确认报告拖动时的实际按键状态。正式系统指针验证在独占的一次性 Windows 环境中检查硬件键状态、前台归属、坐标和 Qt spontaneous 事件。[接受的行为](../adr/0009-r2-scope-decisions.md) · [控制输入对照](https://github.com/JavaZeroo/termforge/actions/runs/46856118243/job/143373000754) · [正式产品的系统鼠标及两个接收端](https://github.com/JavaZeroo/termforge/actions/runs/46858207686/job/143380205642)

## 旧格式坐标与验收范围

WindTerm 在 134×25 网格以旧格式报告第 96 列按下到第 100 列松开，对应位置字节为 `80`、`84`。官方 Microsoft.Windows.Console.ConPTY 1.25 对照中，经 UTF-8 输入管道单发 `84` 时，VT 子进程的 `ReadConsoleW` 实读 U+FFFD；改发 `C2 84` 则实读 U+0084。后者经 UTF-8 应用读取为两个字节，原版对端收到一个。即使从 91 列开始，按住时扩到 134 列也会让松开位置跨过第 95 列。旧报告没有独立于坐标的取消事件。[原版宽网格样本和读回配置](../../research/ui/fixtures/2026-12-02-mouse-reporting.json)

因此只有跟踪和 `?1006h` 同时生效才由应用接收指针。未启用 SGR 时，窄网格、宽网格及拖动中扩宽的手势均保持本地处理，子进程只收到分隔键。跨宽边界的有、无指针两条轨迹中，应用均只读到 `7c`。应用读取分隔键后调用 `GetConsoleScreenBufferInfo` 核对缓冲和窗口，固定 ConPTY 此时发出 `CSI 6n`。两条轨迹的宿主实写均为 `7c 1b5b31323b3152`，其中 `CSI 12;1R` 被 ConPTY 消费。两层都逐字节断言。SGR 使用十进制坐标，覆盖当前 Qt 网格直到 (500,200)。旧格式端到端保留在 #28；其余按钮、组合修饰键、应用模式中途切换按钮的语义尚未验收。固定 Vim 原 DLL 的编辑中缩放要求继续保留。[实际子进程及选区断言](../../src/qt/mouse_reporting_test.cpp) · [#28](https://github.com/JavaZeroo/termforge/issues/28)

## 无修饰垂直滚轮

在 91×25 的实时网格中，依次对第 3 行第 7 至 14 列发送角度增量 `+120、−120、+240、−240、+60、+60、−60、−60`。每次事件后由独立对端读取分隔键。WindTerm 2.7.0 的窗口控件事件和从原生窗口送入的 `WM_MOUSEWHEEL` 各运行两轮，每轮均覆盖七个模式阶段，两种入口的对端字节相同。[输入、逐阶段字节与原件摘要](../../research/ui/fixtures/2026-12-02-mouse-reporting.json)

在 `?1006h` 与任一跟踪模式同时启用时，每个垂直事件恰好发出一条 SGR 报告，上为 `CSI <64;x;yM`，下为 `CSI <65;x;yM`。半格和双格增量都按该次事件的方向报告。默认和关闭跟踪时对端只收到分隔键。只有 `?1000h` 的 WindTerm 对端收到旧式坐标报告，TermForge 在没有 SGR 的模式下仍由本地处理滚轮。

正式 Qt 使用 Windows 系统鼠标分别驱动启用 VT 输入和读取 `MOUSE_EVENT_RECORD` 的子进程。前者逐字节核对宿主管道和实际读取，后者核对八次 `MOUSE_WHEELED`、零基坐标、无按键及旋转方向。Win32 报告中的幅值由固定 ConPTY 转换。本项限于位于实时网格内的无修饰垂直滚轮。[产品入口与真实接收端](../../src/qt/mouse_reporting_test.cpp) · [修前系统事件未到达 VT 应用](https://github.com/JavaZeroo/termforge/actions/runs/47049304012/job/144056871406) · [修后 Windows 系统滚轮与两个接收端](https://github.com/JavaZeroo/termforge/actions/runs/47051177829/job/144063199782)

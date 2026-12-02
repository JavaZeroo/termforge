# 焦点模式查询与回复顺序

WindTerm 2.7.0 在默认、开启和复位焦点模式后，对 `CSI ?1004$p` 依次回复 `CSI ?1004;2$y`、`CSI ?1004;1$y`、`CSI ?1004;2$y`。另外两组输入把 `DSR 5n` 放在焦点查询之前或两个焦点查询之间。两次独立的 91×25 Telnet 会话均按请求顺序回复，每组以已知坐标的 CPR 结束。独立的原版前台窗口切换验证覆盖默认、开启和复位三种模式，各阶段只收到了分隔键。[五阶段字节夹具](../../research/ui/fixtures/2026-12-02-focus.json) · [实际前台窗口切换](https://github.com/JavaZeroo/termforge/actions/runs/46828606052/job/143279785403)

固定微软源码 `dc8ae365847d41f62d1ebca93815bb00959bc12f` 的 `AdaptDispatch::RequestMode` 可以读取应用设置的 `TerminalInput::Mode::FocusEvent`。ConPTY 同时为原生 Win32 输入要求宿主始终订阅焦点，并在应用关闭该模式时重新发出 `?1004h`。既有正式文件对在五组输入中仅传递普通状态回复和 CPR。实验中由 ConPTY 直接写子进程输入虽然答对前三个查询，却在后两组中把焦点回复提前到了宿主的设备状态回复之前。[既有文件对](https://github.com/JavaZeroo/termforge/actions/runs/46834833932/job/143300602927) · [直接写入的顺序负例](https://github.com/JavaZeroo/termforge/actions/runs/46835283312/job/143302076614)

## 正式宿主接口

用户于 2026-12-02 确认采用新接口，正式 Qt 会话要求固定源码版提供 `ConptyCreatePseudoConsoleWithOrderedFocusQueries`。创建方在 conhost 启动前将 128 位随机会话标识写入私有信号管道。conhost 读取标识后再启动常规信号处理。加载到缺少新入口的 DLL 时，正式入口报告缺少的符号并终止启动。标准入口继续服务既有的独立诊断。[加载器](../../experiments/conpty/backend.hpp) · [固定源码修订](../../experiments/conpty/upstream/r29-native-map.patch)

conhost 在完整的公有 DECRQM 之后立即写入带会话标识的焦点状态事件，其中的值来自解析该条查询时的应用模式。事件和后续 VT 输出共用有序通道。Qt 的传输层沿用原生 resize 记录的标识校验机制，在事件处先提交此前的终端回复，再提交 DECRPM。通用 VT 解析器继续接收原始字节。子进程自行打印相同格式但不同标识的 OSC 时，传输层将其当作普通输出。[传输解码](../../experiments/conpty/ordered_metadata.hpp) · [Qt 会话](../../src/qt/terminal_session.hpp)

`qt_focus_queries` 用同一真实子进程对照五阶段字节、拆成两次写入的查询和伪造记录。解码器回归覆盖逐字节分块、多条记录、普通输出中的不同标识，以及已匹配身份的截断和非法状态。独立的 Windows 前台窗口用例同时验证显式 VT 输入与 Win32 `FOCUS_EVENT`。固定格 Vim 和原 MSYS DLL 在 resize 后的首键验收分别跟踪。[正式回归](../../src/qt/focus_comparison.hpp) · [termforge.6 真实接收字节及 Win32、缩放、固定格 Vim 回归](https://github.com/JavaZeroo/termforge/actions/runs/46845315378/job/143335984754)

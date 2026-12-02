# R2 固定 TUI 与应用输入矩阵

正式验收使用自主 C++ 核心、Qt Widgets 和随包固定源码微软 ConPTY。当前冻结了 Microsoft More 和 Git for Windows 自带的 Vim。表中的真实接收端包括固定应用的文件、退出后的原 cmd 或独立控制台子进程。原版协议通过 WindTerm 2.7.0 的本机直连 Telnet 对端取样。各样本的系统、应用版本和配置分别列在其记录中。[验收合同](../milestones/R2-local-terminal.md) · [#28](https://github.com/JavaZeroo/termforge/issues/28)

## 固定应用

| 应用与入口 | 动作与验收端点 | 状态 |
|---|---|---|
| More.com 10.0.26100.1，`more.com pager.txt`，英文提示，100 行 CRLF 文件 | 80×24 进入，空格翻页，第二页缩窄到 60×24，回车前进一行，q 退出。四次核对正文和分页提示，缩窄后核对 `CSI 24;18R`。原 cmd 计算得到 750。 | 正式 Qt 路径通过。[版本、哈希与完整网格](tui-more-trajectory-2026-11-02.md) |
| Vim 9.1 patches 1–532，Git for Windows 2.46.0，`vim -Nu NONE -n -i NONE`，固定原版 MSYS DLL、terminfo | 固定 80×24 进入备用屏，`i` 编辑，Esc 后 `:wq`。核对五次 CPR、一次 DA2、17 字节文件、退出码 0、主屏内容和历史、原 cmd 的 750。 | 正式 Qt 路径通过。[固定输入与重复实测](tui-vim-trajectory-2026-11-02.md#固定-8024-的正式-qt-用例) |
| 同一 Vim 和 DLL，固定 80×24，UTF-8 编辑配置 | 在 Windows QPA 的备用屏输入正文，再按 Ctrl+Shift+V 从系统剪贴板粘贴“中-Z”。核对一对括号、UTF-8 实写、Vim 网格和绘制、Esc 与保存。精确文件 22 B，退出后主屏、回看、粘贴模式恢复，原 cmd 返回 750，监督 Job 的 5 个进程全部退出。 | 正式固定 ConPTY 通过。此 UTF-8 用例设置 LC_ALL=C.UTF-8 与 Vim 的 encoding/fileencoding，原有固定尺寸用例继续保留 LC_ALL=C。[真实粘贴、文件字节及回收](https://github.com/JavaZeroo/termforge/actions/runs/46856402715/job/143373985897) |
| 同一 Vim 和 DLL，编辑中 80×24 → 60×12 | 首键、完整正文、精确保存、退出和主屏恢复须在同一轮连续完成。 | 重复验证在缩放后停止。原 DLL 的支持要求保留。[正式失败样本](https://github.com/JavaZeroo/termforge/actions/runs/45829541052/job/139942396030) |

其他 TUI 尚无本矩阵所需的冻结身份及正式全程轨迹。cmd 在上述两项中用于启动及验证退出恢复。PowerShell 等其他 shell 的生命周期由其责任项记录。历史 Alacritty、系统 ConPTY、同源码修补 MSYS DLL 各有独立配置身份。[当前能力](../FEATURES.md) · [应用运行库对照](vim-msys-runtime-prototype.md)

## 查询、输入模式与子进程

| 请求或动作 | 核心或传输持有的状态 | Qt 行为与独立接收端 |
|---|---|---|
| DSR 5n、6n | 核心计算设备状态或当前一基行列。 | Qt 回写后，真实子进程读回 `CSI 0n` 与定位后的 CPR。More 的真实缩窄轨迹另核对应用触发的 CPR。[原版查询](../../research/ui/fixtures/2026-11-27-device-queries.json) · [设备状态实测](https://github.com/JavaZeroo/termforge/actions/runs/45925233191/job/140264887075) |
| DA2、OSC 10/11 | 核心支持无参数及零参数 DA2、默认前景与背景查询。 | 真实子进程读回 `CSI >65;330;0c` 和两种默认色。OSC 请求支持 BEL/ST，回复均以 ST 结束。非零 DA2 与动态设色没有验收。[DA2](../../research/ui/fixtures/2026-11-27-secondary-device-attributes.json) · [默认色](../../research/ui/fixtures/2026-12-01-osc-default-colors.json) |
| DA1 启动探测 | strict 回放声明 `CSI ?6c`。正式 recovery 对启动 DA1 静默。 | More 和 Vim 的实测输入保留该启动策略。WindTerm 对直接 DA1 的回复单列在原版记录。[启动行为](tui-more-trajectory-2026-11-02.md) · [原版采样](../../research/ui/fixtures/2026-11-27-device-queries.json) |
| DECCKM 与 Ctrl | 核心保存应用光标模式。 | 上、下、右、左、Home、End 随模式在 CSI/SS3 间切换。23 个 Ctrl 字母在三阶段发送同一控制码，另有 Ctrl+L/T/V 界面快捷键。真实子进程逐字节读回。[光标键](../../research/ui/fixtures/2026-11-27-cursor-keys.json) · [Ctrl 字母](../../research/ui/fixtures/2026-12-01-control-letters.json) |
| 括号粘贴 `?2004h/l` | 核心保存会话粘贴模式。 | Windows 系统剪贴板包含单行或多行文字时，Qt 在开启状态为一次粘贴加一对边界标记。真实子进程核对 UTF-8、换行、取消及长文本分块。[子进程和原版](https://github.com/JavaZeroo/termforge/actions/runs/45953212452/job/140353620980) |
| 焦点事件及 `?1004$p` | 固定 ConPTY 在查询时采样应用状态，并按输出顺序送至 Qt。 | 真实窗口切出再切回在三阶段分别仅收到分隔键。真实子进程读回 2、1、2 及两组混合回复；显式原生控制仍产生两个 Win32 FOCUS_EVENT。[固定来源与对照](r28-focus-mode-query.md) |
| 鼠标 `?1000`、`?1002`、`?1003`、`?1006` | 正式核心尚无对应的输入模式实现。 | 受控取证在两次从空配置启动的原版会话中，按下、拖动和松开同一位置，七阶段对端字节相同。启用时原版可发按下和松开，部分模式还报告拖动。[原版逐阶段字节](../../research/ui/fixtures/2026-12-02-mouse-reporting.json) |

正式固定源码 ConPTY 的同输入诊断核对了实际 Qt 写入与真实子进程读回。第 3 行由第 7 列向第 10 列拖动，终端光标保持在第 12 行。原版两轮都在四个开启阶段发出鼠标报告，Qt 路径在七阶段都只发送随后的分隔键。原版在 SGR 拖动中返回 `CSI <32;10;3m`，松开时返回 `CSI <3;10;3m`。将原样字节送给固定 ConPTY 的原生 Win32 子进程，三个 MOUSE_EVENT 的按钮状态为 1、0、0。改用按住的 `M` 和左键松开 `<0;10;3m` 对照，则为 1、1、0。两组位置和移动标记相同。此对照的 Qt 手势通过窗口事件投递，Win32 两组为传输输入控制。[逐组读回与原生事件](https://github.com/JavaZeroo/termforge/actions/runs/46853571769/job/143364220214) · [xterm SGR 编码](https://invisible-island.net/xterm/ctlseqs/ctlseqs.html#h3-Extended-coordinates)

另在一次性 Windows runner 的实际前台窗口用系统鼠标完成同样的左键拖动。两次新的 WindTerm 会话均为 63×20，系统在按下后及跨格移动后都报告左键仍被按住，松开后清零。两次对端读回与 91×25 的窗口事件样本相同。此处只复核 1002 与 1006 同时开启的路径。[原版系统指针、前台与对端读回](https://github.com/JavaZeroo/termforge/actions/runs/46855213105/job/143369889532)

## 原 DLL 缩放的责任边界

在 Windows 11 的独立运行库诊断中，MSYS 一个线程 Peek 到 resize 事件，释放输入锁发送 SIGWINCH，另一个线程读走该事件。第一个线程恢复后按旧数量调用 Read，实际消费了后到的首键。录得的 `read(0)` 从第二个字节开始。托管 Qt 的缩放失败保留其传输和网格证据。Win32 的 Peek 只读取当前记录，后续 Read 从届时的队首取记录。这两次调用之间并无记录预留。此处的快照有效性由 DLL 内持锁和消费的代码管理。[失败的调用顺序](vim-msys-input-boundary.md) · [固定源码](https://github.com/git-for-windows/msys2-runtime/blob/2e2ef940151485490aff0c7b00c00965ef7a71a4/winsup/cygwin/fhandler/console.cc#L1488) · [PeekConsoleInput](https://learn.microsoft.com/en-us/windows/console/peekconsoleinput) · [ReadConsoleInput](https://learn.microsoft.com/en-us/windows/console/readconsoleinput)

研究修订先在锁内消费已处理前缀，再释放锁发送信号。同源码未修补重建复现，修补后原方法四轮通过，DLL 哈希随之改变。仅升级到 MSYS 3.6.10 和整包升级到 Git for Windows 2.56.1/Vim 9.2 均另有失败样本。当前没有已证实的宿主侧根因修复可在保留原 DLL 哈希和 Win32 输入语义的条件下解除此项。按键重发、等待时间或偶然通过无法证明应用收到了原输入。[同源码对照](vim-msys-runtime-prototype.md) · [用户保留的原 DLL 合同](https://github.com/JavaZeroo/termforge/issues/28)

#27 的屏幕切换和 #29 的尺寸回归已进入正式 Qt 套件。与 #30 的联合动作已覆盖上述 UTF-8 Vim 粘贴；Vim 编辑中缩放的流水线继续使用原 DLL 合同。最终开发包按 #35 另行复验。[正式 Qt 同提交回归](https://github.com/JavaZeroo/termforge/actions/runs/46847724338/job/143344192429)

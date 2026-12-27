# Windows 终端键盘、剪贴板与查找

## 取样范围

固定 WindTerm 2.7.0 Windows x64，初始配置仅关闭自动复制，键盘布局 00000409。原版的程序与发行文件摘要在各组夹具中。使用自有进程、测试配置和合成正文。独立对端只记录测试序列。以下分开记录原版发送的字节、Qt 的本地动作、固定 ConPTY 的实际写入和子进程读回。未覆盖右侧修饰键、AltGr、所有布局、任意组合快捷键或所有管理命令。

## 编辑键和功能键

在 Windows 11 x64 的私有非输入桌面，仅向原版所属窗口发键。Set 1 扩展键使用 `0x100` 位，核对 Win32 消息以及原版 Qt 5 的按下、释放和快捷键处理。每组都在默认、DECCKM 开启和复位三种状态下各取两个新会话，独立 Telnet 对端在每次松键后查询光标，用两次回复间的全部字节确定结果。共 6 个编辑键会话、24 个功能键会话。原先用来分隔按键的 `CSI 1;2R` 也可能是 Shift+F3，功能键改用固定 `CSI 4;6R` 并重采。不能按出现次数猜测 F3 或光标回复。

| 范围 | 原版对端结果，三个阶段相同 |
|---|---|
| [24 个编辑键](../../research/ui/fixtures/2026-12-27-edit-keys.json) | Home/End 的单修饰形式为 `CSI 1;mH/F`，PageUp/PageDown 为 `CSI 5;m~`、`CSI 6;m~`。普通 Tab 为 `09`，Shift+Tab 为 `CSI Z`。四种 Backspace 均为 `7f`。Delete 为 `CSI 3~`，Ctrl/Alt+Delete 和 Alt+Insert 带修饰参数，Insert 为 `CSI 2~`，Shift+Enter 为 `0d`。 |
| [45 个功能键](../../research/ui/fixtures/2026-12-27-function-keys.json) | F1–F4 为 SS3 加 P–S。F5–F12 使用 CSI、15/17/18/19/20/21/23/24 加 `~`。单修饰时前四个改为 `CSI 1;m` 加末字母，其余数字后加 `;m`。Shift、Alt、Ctrl 分别用 2、3、5。共 12 个普通、11 个 Shift、12 个 Ctrl 和 10 个 Alt 组合。 |
| 未列入 45 个终端按键的组合 | Alt+F3 见下文。Alt+F4 属于窗口关闭。原版 Shift+F10 观测到 `ScintillaEditBase` 的 ContextMenu 事件和 `QMenu` 显示，试验中向弹出层派发 Esc 后仍未取得可靠的菜单关闭及完整后续输入轨迹，终止并回收了自有 Job。菜单项没有逐项等价结论。 |

[Qt 验证入口](../../src/qt/unicode_input_test.cpp)分开使用离屏公共键事件和[托管 Windows 的扫描码输入](../../src/qt/hosted_key_input.hpp)。后者检查焦点和自发 Qt 事件，E0 扩展扫描码按 Qt 6 的表示核对。写入固定 ConPTY 和独立接收器文件须同时满足逐阶段字节预期。[正式构建及真实输入](https://github.com/JavaZeroo/termforge/actions/runs/52059915109/job/160970375886)另保留原有的方向键和美式 Alt 可打印键组。

### Shift+F10 的两层菜单

[原修订的托管 Windows 检查](https://github.com/JavaZeroo/termforge/actions/runs/52064476649/job/160984820851)在第二组接收器仍运行时超时，25 秒上限未调整。本机另用同版 Qt 的 MinGW 构建在独立非输入桌面定位。直接投递键盘来源的 `WM_CONTEXTMENU` 时，Qt 弹出菜单经一次 Esc 即返回。向自有窗口投递带左 Shift 的 F10 按下和松开后，Qt 菜单虽已关闭，`GetGUIThreadInfo` 连续两次显示 `flags=12`，菜单拥有者仍为终端主窗口，同时具备 `GUI_INMENUMODE` 与 `GUI_SYSTEMMENUMODE`。向该窗口补第二次 Esc 后才返回。

产品在当前终端上注册控件级 `Shift+F10`，把菜单定位在输入光标处，避免由 Windows 默认处理另外启动系统菜单。本机相同的键盘消息路径一次 Esc 即返回，独立接收文件为 `7a627a`，其中 b 是紧随菜单的普通按键。仅对 TermForge 确认上述原因，未据此推断原版试验卡住的根因。

## 粘贴、复制和本地前缀

[托管 Windows 原版采样](https://github.com/JavaZeroo/termforge/actions/runs/52058709843/job/160966471489)对[本地 Shell](../../research/ui/fixtures/2026-12-27-shell-shortcuts.json)和[直连 Telnet](../../research/ui/fixtures/2026-12-27-terminal-shortcuts.json)分别跑两次。每次设置独立的测试剪贴板初值，按键之间发 `|` 以区分相邻的零字节动作。两种入口结果一致。

* Ctrl+V 发控制码 `16`，不读取剪贴板。Shift+Insert 和 Ctrl+Shift+V 粘贴剪贴板的当前文本。
* Ctrl+Insert、Shift+Delete 和 Ctrl+Shift+C 复制已选行，系统剪贴板含中文、组合重音和这条完整行的 CRLF，三者都没有向应用写入字节。文档末尾没有后继行时，选区不额外制造换行。
* TermForge 对固定本地 Shell 夹具使用 Windows 扫描码，对 Telnet 字节预期使用 Qt 事件，两者都核对系统剪贴板与真实接收器。[产品快捷键及固定 Vim 回归](https://github.com/JavaZeroo/termforge/actions/runs/52059915109/job/160970375886)使用的是固定 ConPTY 本地进程，产品没有新增 Telnet 客户端。

[原版 Shell 的三组连续按键](../../research/ui/fixtures/2026-12-27-shell-chords.json)分别在两个新会话启动同一 `getwch()` 接收器，逐步采样文件长度。Ctrl+T 后的 a、Esc、Shift+A、Enter 或 Ctrl+A 均未送至子进程，紧接着的 b 每次都可到达。另在 Telnet 上于 220、2400、6200 毫秒后输入 a，均观察到前缀仍有效。产品保留下一个组合键，纯修饰键转换不消费前缀。切走、隐藏、开始输入法组合或结束会话会清理当前前缀。管理对话框未实现，状态栏明确提示。

## Ctrl+L 与主屏历史

[原版输入、正文及位置](../../research/ui/fixtures/2026-12-27-clear-screen.json)保留第一次采样 `cases` 和控制发送时刻的 `settled_cases`。初版只记录了最终容量，未记下写入时的行数。固定回环连接先发 91×24，再发 91×25。末行、已有历史、原点模式和已空页四组各用两个新进程在首次通知后发正文，完整复现了初版记录。全部 13 组各另用两个新进程，等第二次通知后才发送。

| 清屏前的动作 | 在 24 行时发正文 | 在 25 行时发正文 |
|---|---|---|
| 定位第 25 行末列并写 X | `24;91R` | `25;91R` |
| 连续滚动写到 Last | `24;5R` | `25;5R` |
| 行 3–11 内开 DECOM 后定位写 Alpha | `4;7R` | `2;7R` |

[Qt 验证](../../src/qt/clear_screen_comparison.hpp)固定 91×25，关闭滚动条占位。同一轮连续两次 Ctrl+L 后立即输入 a。三次 CPR、应用接收顺序、清屏时与写入 Y 后的 Win32 字符和光标、历史正文以及最终绘制分别检查。使用稳定尺寸组的原值。已有历史、软折行、显式空格、光标以下的内容、末行和样式均参与比较。备用屏保留应用内容和位置。

[本地 Shell 与 Telnet 的独立复测](../../research/ui/fixtures/2026-12-27-clear-shell.json)分别在普通主屏、仅有边距、启用相对原点三种情况下连按两次 Ctrl+L。每种传输各两轮，每轮七个阶段。原版 Shell 清屏后将 Y 画在新页物理首格。控制台仍保留旧文字及清屏前的坐标，接着定位到 1,1 写 C，会把之前的 AlphaY 重新带回。原版 Telnet 在相对原点场景将 Y 放在滚动区首行。两者不能只靠清屏后的 `1;1R` 区分。产品保留本地首格位置，按有序清屏信号同步主屏与原生缓冲区，原生旧字重现按缺陷处理。边距、原点模式及笔色保留，快捷键本身不传给应用。

应用发 `CSI 2 J` 保留光标。Qt 主屏把截至最后一行非空格正文的物理行移入有界历史，保留行身份及软折行。Ctrl+L 还保留单独写过空格的尾行。两者均不为重复清空的空页新增历史。`CSI 3 J` 单独清历史。严格差分配置仍沿用原 ED2 策略。

## 查找关闭后的选区

原版打开查找、输入 `needle`、回车并按 Esc 后，80 条记录的命中停在第 78 条（从 0 起算）。连续两次 Alt+F3、两次 Alt+Shift+F3 依次命中 79、0、79、78。选区可复制，焦点在终端，四次跳转均不写入子进程。空查询用例和带查询用例的前后分隔字节均为 `7a627a`。产品从相同的 80 行打开查询，先自动命中第 79 条，再由回车定位至第 78 条。[面板和导航复测](r30-find-grid.md)另覆盖输入后立即跳转、改词、滚动回看和缩放。原版偏移包含每行的 LF，产品使用源行身份和列号。产品沿用字面查找和最多 1024 个命中的限制。输入新命令、切换焦点或手动滚动会取消待完成的跳转。

[修正前的离屏失败](https://github.com/JavaZeroo/termforge/actions/runs/52063159749/job/160980642876)丢失可复制选区。[另一次失败](https://github.com/JavaZeroo/termforge/actions/runs/52064142379/job/160983754518)仍有选区但位置错误。同一份 [386ba28 构建](https://github.com/JavaZeroo/termforge/actions/runs/52064488332)在本机 Windows 11 的首轮离屏检查也出现位置错误，监督 Job 结束时活动数为零。重复计划上限 20 轮，首错即停。

本机另用 Qt 6.10.3 MinGW、GCC 16.2 和已核对的 `termforge.17` 做定位。观察到第 78 行的 33 个字节在滚动条出现前后相同。80→78 列的真实复制映射逐一保留了 1600–1632 号单元格，余下 45 格为未映射的右边距。行身份仍为 79，旧实现把硬换行变成无换行，导致选区失效。接下来查找从视图顶部第 58 行重新开始。延后滚动条占位到选区建立后可固定复现这个顺序。

[核心处理](../../experiments/core/screen.hpp)只在旧行确实以硬换行结束、主机没有标记软折行、原文完整且列映射连续时保留该边界。[反例](../../experiments/core/selection_test.cpp)覆盖丢失显式尾空格、相同字符的来源次序交换和硬换行变为软折行。原有选区对正文、跨度、边界和行身份的校验继续有效。修正后本机独立 MinGW 诊断程序按预定 20 轮完成，每轮包括自然时序和延迟占位，各 Job 均有 10 个进程、活动与强制终止计数为零。正式 MSVC 构建单独核对。

[后续的独立失败](https://github.com/JavaZeroo/termforge/actions/runs/52065604623/job/160988382749)发生在按 Esc 前。同一 `720a9a5` 构建本机前十次通过，第 11 次失败。诊断程序观察到 80→78 列后命中的行身份仍为 59，版本从 35 到 36。搜索已经完整返回 80 条，当前命中仍引用旧版本，绘制时失去了当前选择。保留硬换行未覆盖这个情况。

[`811cf57`](https://github.com/JavaZeroo/termforge/commit/811cf572defb731abd046ee5ec132e1ad2a57a47) 在绘制和导航前用屏幕代际、行身份、列和有效匹配重新定位当前命中。后续加入同一单元格内的字节边界。过期正文没有对应命中时仍失效。独立 MinGW 构建 30 次通过。另在本机运行[正式 MSVC 构建](https://github.com/JavaZeroo/termforge/actions/runs/52067831919/job/160995487626)的离屏按键检查，按首次失败即停的计划完成 20 次。每次外层 Job 共 12 个进程，活动与强制终止均为零。查找框关闭后和打开时的两种失效分别核对。

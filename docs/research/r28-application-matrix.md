# R2 固定 TUI 与应用输入矩阵

正式验收使用自主 C++ 核心、Qt Widgets 和随包固定源码微软 ConPTY。当前冻结了 Microsoft More 和 Git for Windows 自带的 Vim。表中的真实接收端包括固定应用的文件、退出后的原 cmd 或独立控制台子进程。原版协议通过 WindTerm 2.7.0 的本机直连 Telnet 对端取样。各样本的系统、应用版本和配置分别列在其记录中。[验收合同](../milestones/R2-local-terminal.md) · [#28](https://github.com/JavaZeroo/termforge/issues/28)

## 固定应用

| 应用与入口 | 动作与验收端点 | 状态 |
|---|---|---|
| More.com 10.0.26100.1，`more.com pager.txt`，英文提示，100 行 CRLF 文件 | 80×24 进入，空格翻页，第二页缩窄到 60×24，回车前进一行，q 退出。四次核对正文和分页提示，缩窄后核对 `CSI 24;18R`。原 cmd 计算得到 750。 | 正式 Qt 路径通过。[版本、哈希与完整网格](tui-more-trajectory-2026-11-02.md) |
| Vim 9.1 patches 1–532，Git for Windows 2.46.0，`vim -Nu NONE -n -i NONE`，固定原版 MSYS DLL、terminfo | 固定 80×24 进入备用屏，`i` 编辑，Esc 后 `:wq`。核对五次 CPR、一次 DA2、17 字节文件、退出码 0、主屏内容和历史、原 cmd 的 750。 | 正式 Qt 路径通过。[固定输入与重复实测](tui-vim-trajectory-2026-11-02.md#固定-8024-的正式-qt-用例) |
| 同一 Vim 和 DLL，固定 80×24，UTF-8 编辑配置 | 在 Windows QPA 的备用屏输入正文，再按 Ctrl+Shift+V 从系统剪贴板粘贴“中-Z”。核对一对括号、UTF-8 实写、Vim 网格和绘制、Esc 与保存。精确文件 22 B，退出后主屏、回看、粘贴模式恢复，原 cmd 返回 750，监督 Job 的 5 个进程全部退出。 | 正式固定 ConPTY 通过。此 UTF-8 用例设置 LC_ALL=C.UTF-8 与 Vim 的 encoding/fileencoding，原有固定尺寸用例继续保留 LC_ALL=C。[真实粘贴、文件字节及回收](https://github.com/JavaZeroo/termforge/actions/runs/46856402715/job/143373985897) |
| 同一 Vim 和 DLL，编辑中 80×24 → 60×12 | 首键、完整正文、精确保存、退出和主屏恢复须在同一轮连续完成。 | 限定修正后，原 DLL 在固定 CI 和本机各十轮通过。[先前失败、调用顺序与反例](r28-vim-resize-waits.md) · [正式失败样本](https://github.com/JavaZeroo/termforge/actions/runs/45829541052/job/139942396030) |
| 同一 Vim 和 DLL，字号往返后再缩小窗口 | 插入过程中四次改变字号，在每次 VimResized 后核对首键及屏幕，再按上行流程到 60×12 后保存并返回 cmd。 | [原版对照、本机实测与用户确认的尺寸修正](r30-font-zoom.md) |

另在同一轮用原 DLL 从 80×24 缩至 60×12，再输入、粘贴、拖选复制 `TUI中-Z`、保存并退出，逐项核对系统剪贴板、文件、主屏恢复和自有 Job。[首次组合用例](https://github.com/JavaZeroo/termforge/actions/runs/52054699839/job/160953653059)使用 `ae5e520`，固定后端为 `termforge.15`。

另从[解压包的默认入口](https://github.com/JavaZeroo/termforge/actions/runs/52064142379/job/160983754518)启动相同的 Vim 和 More。独立[窗口观察器](../../tools/qt_archive_tui.py)先用固定字符行校准实际客户区字形掩码，再核对 Vim 编辑缩放前后首行、输入 `TUI`、保存后主屏标记、More 四页共 96 行和原 cmd 的 750。私有桌面用窗口消息，保存 `TF_CANDIDATE_TUI` 加 LF。托管桌面用 SendInput，另从第二个标签的历史选区粘贴 `A中é|Z`，核对 LF 前的 `41 e4 b8 ad 65 cc 81 7c 5a` 九个字节。两次均在未改动的入口完成。该 CI 的独立离屏查找用例失败，见[滚动条复现](r30-terminal-keys.md)，本条仅引用解压包步骤。客户区采样不涉及桌面实际合成，文件及独立应用回复用例分别核对。

其他 TUI 尚无本矩阵所需的冻结身份及正式全程轨迹。cmd 在上述两项中用于启动及验证退出恢复。PowerShell 等其他 shell 的生命周期由其责任项记录。历史 Alacritty、系统 ConPTY、同源码修补 MSYS DLL 各有独立配置身份。[当前能力](../FEATURES.md) · [应用运行库对照](vim-msys-runtime-prototype.md)

### 固定 Vim 原生粘贴的超时

固定原 DLL、80×24 和 Windows QPA 的两次托管任务在 25 秒监督期限到达时仍有 5 个活动进程。其中一次的最后记录是 `clipboard-published`，下一处断言已经包含 Vim 编辑网格、绘制及传输字节。随后在同一产品源码上细分观测点，独立 `ReadConsoleW` 接收程序完整读到带一对括号的 17 字节。连续启动的 12 个 Vim 都写出预期的 22 字节文件，退出后由原 cmd 返回 750，各监督 Job 的活动及强制终止进程数均为零。[两次原始失败与分阶段记录](data/r28-vim-paste-stall.json)

另一轮由 Vim 的 `TextChangedI` 在首行正文完整匹配时创建标记。一次粘贴的最后一批字节写入管道后约 281 毫秒，观察器同时看到了 Vim 标记和 ConPTY 返回的“中”。此后 Qt 仍在绘制窗口，该次 `Paint` 共耗时 3000 毫秒，最终网格及文件均正确。两次原始超时缺少同样的观察点，停顿位置仍未确定。[Vim 缓冲区、子进程回显与 Qt 事件的同轮记录](https://github.com/JavaZeroo/termforge/actions/runs/47050565884/job/144061159735)

两个独立的新 Windows 运行器进一步给首个汉字格的 `QPainter::drawText` 单独计时。先在离屏图像画 `A` 的一组，Vim 正文和回显都已送达，窗口首次画“中”耗时 11312 毫秒，两次线程采样均处于该调用中。另一组先在离屏图像用同一字体画“中”，这一步耗时 2703 毫秒，随后正式窗口画“中”在一个计时刻度内完成。两组均通过原文件和恢复断言。事后单独的 `QTextLayout` 都报告 `MS UI Gothic` 的字形 2928，这些采样没有区分绘制调用内部的字体匹配、加载与光栅化用时。[ASCII 对照](https://github.com/JavaZeroo/termforge/actions/runs/47051856724/job/144065503601) · [汉字对照](https://github.com/JavaZeroo/termforge/actions/runs/47051856724/job/144065503970)

在另外两台独立运行器上，粘贴前先用终端字体做一次离屏排版。排版“中”时，包含 `QTextLine::setLineWidth` 的区间耗时 2,386,723 微秒，随后 `alphaMapForGlyph` 的区间耗时 76 微秒。排版 `A` 时两项分别为 14 和 24 微秒。粘贴“中-Z”后，窗口首次画“中”时，汉字组的起止时间落在同一计时刻度，ASCII 组耗时 2468 毫秒。两组均写出预期的 22 字节，原 cmd 返回 750，各自的 5 个进程全部自然退出。[汉字排版](https://github.com/JavaZeroo/termforge/actions/runs/47056173871/job/144079999875) · [ASCII 排版](https://github.com/JavaZeroo/termforge/actions/runs/47056173871/job/144080000179)

这次离屏排版的主要等待出现在取得字形位图之前。每组只有一个样本，分段计时包含上一条日志的写入开销。字体匹配、加载及文字整形各自的耗时仍待定位，早先窗口绘制和两次超时的内部调用也缺少对应采样。[原始分段时间与观测边界](data/r28-vim-paste-stall.json)

在 [`d420d56` 的一次独立运行](https://github.com/JavaZeroo/termforge/actions/runs/48921110048/job/150460267720)中，固定 80×24 的粘贴再次超过 25 秒。最后两条观测为系统读取返回 `expected_text=1`、Qt 状态 `Pasted`，没有到达 `pasted-grid-verified`。当时 Job 内还有五个进程，监督器回收后归零。没有这一轮的 Vim 缓冲区、绘制栈或已保存文件证据，无法把超时归于字体或 MSYS。该运行尚未启动编辑中缩放。后续工作流在构建成功且未取消时单独执行手动请求的缩放检查，保留前面检查的失败和原期限。

## 查询、输入模式与子进程

| 请求或动作 | 核心或传输持有的状态 | Qt 行为与独立接收端 |
|---|---|---|
| DSR 5n、6n | 核心计算设备状态或当前一基行列。 | Qt 回写后，真实子进程读回 `CSI 0n` 与定位后的 CPR。More 的真实缩窄轨迹另核对应用触发的 CPR。[原版查询](../../research/ui/fixtures/2026-11-27-device-queries.json) · [设备状态实测](https://github.com/JavaZeroo/termforge/actions/runs/45925233191/job/140264887075) |
| DA2、OSC 10/11 | 核心支持无参数及零参数 DA2、默认前景与背景查询。 | 真实子进程读回 `CSI >65;330;0c` 和两种默认色。OSC 请求支持 BEL/ST，回复均以 ST 结束。非规范 DA2 样本写入正文的行为见[属性参数对照](r28-da1-startup-handshake.md#非规范参数的原文与光标)。动态设色没有验收。[DA2](../../research/ui/fixtures/2026-11-27-secondary-device-attributes.json) · [默认色](../../research/ui/fixtures/2026-12-01-osc-default-colors.json) |
| DA1 启动探测与应用查询 | strict 回放声明 `CSI ?6c`，recovery 对裸请求静默。正式 Qt 通过有序事件区分启动与应用。 | 启动零写入。应用无参、零参、DECID、重复和混合查询逐字节核对了宿主写入及子进程读回。属性列表只用于兼容。[原版两轮](../../research/ui/fixtures/2026-12-26-primary-device-attributes.json) · [修前轨迹](data/r28-primary-device-attributes.json) · [回复与边界](r28-da1-startup-handshake.md) |
| DECCKM 与 Ctrl | 核心保存应用光标模式。 | 上、下、右、左、Home、End 随模式在 CSI/SS3 间切换。23 个 Ctrl 字母在三阶段发送同一控制码，Ctrl+V 在独立本地 Shell 和 Telnet 样本均为 `16`。Ctrl+L 为本地清屏，Ctrl+T 是下一个组合键的前缀。真实子进程逐字节读回。[光标键](../../research/ui/fixtures/2026-11-27-cursor-keys.json) · [Ctrl 字母](../../research/ui/fixtures/2026-12-01-control-letters.json) |
| 括号粘贴 `?2004h/l` | 核心保存会话粘贴模式。 | Windows 系统剪贴板包含单行或多行文字时，Qt 在开启状态为一次粘贴加一对边界标记。真实子进程核对 UTF-8、换行、取消及长文本分块。[子进程和原版](https://github.com/JavaZeroo/termforge/actions/runs/45953212452/job/140353620980) |
| 焦点事件及 `?1004$p` | 固定 ConPTY 在查询时采样应用状态，并按输出顺序送至 Qt。 | 真实窗口切出再切回在三阶段分别仅收到分隔键。真实子进程读回 2、1、2 及两组混合回复；显式原生控制仍产生两个 Win32 FOCUS_EVENT。[固定来源与对照](r28-focus-mode-query.md) |
| 鼠标 `?1000`、`?1002`、`?1003` 与 `?1006` | 核心记录四种模式。启用跟踪后按 1006 选择 SGR 或传统编码。 | 默认与关闭时保留本地选择。左键按下、移动、松开、悬停和无修饰垂直滚轮均有真实接收端。原生 Win32 按钮状态依次为 1、1、0。传统格式覆盖第 96 列、高位行、223 截顶、拖动中扩宽以及修饰组合。[原版、差异与产品输入](r28-mouse-reporting.md) |

[终端按键与本地快捷键](r30-terminal-keys.md)列出 24 个编辑键、45 个功能键在三种应用光标状态下的逐键字节，另列 Ctrl+L 的历史和位置差异、Ctrl+T、Ctrl+V、复制与粘贴、关闭查找后的前后跳转和菜单边界。终端不发送字节的动作须另查焦点、选区或剪贴板。

固定 WindTerm 的 Windows 按键消息和独立 Telnet 对端给出三阶段修饰键对照。四个方向的左 Shift、Alt、Ctrl 分别发送 `CSI 1;2`、`CSI 1;3`、`CSI 1;5` 加方向末字母，开启和复位 DECCKM 均保留该编码。Alt+A、Alt+Y、Alt+8 和 Alt+反引号只发送原字符。Alt+B 后焦点进入 `LineEdit`，Alt+7 时焦点留在终端，Ctrl+Shift+F 时进入查找 `ComboBox`；这三个本地操作均没有发送字节。主组和扩展组各在两个新会话中运行，逐键对照到达 Qt 的实际按键与对端分隔符之间的十六进制字节。[修饰键、普通键与本地快捷键的原版对照](../../research/ui/fixtures/2026-12-02-modified-keys.json)

在明确读回 US 布局 `00000409` 的默认远端终端中，又将每个左 Alt 字母或顶排数字放入两个独立的新会话。15 个字母 A、C、E、F、H、I、J、K、L、Q、U、V、X、Y、Z 与数字 8、9 都只发送相应的小写字母或数字。其余 19 个组合在两个对端 CPR 之间均为零字节，延迟至少 1.8 秒复核也一致。B、G、O、S 的焦点进入 `CommandPalette`，D 进入地址栏，N 打开 `SessionDialog`。其他零字节结果保留逐键焦点与原版默认绑定的记录。该全量表覆盖初始 DECCKM。[36 个组合的原版事件、焦点和原始回复](../../research/ui/fixtures/2026-12-02-us-alt-alphanumeric.json)

同样的 US 布局与单会话条件下，左 Alt 配合 11 个未加 Shift 的 ANSI 主区标点，反引号、减号、等号、反斜杠、逗号、句点和斜杠都只发送标点本身。左右方括号、分号和单引号均无对端字节；起始焦点位于终端时，方括号操作后仍在终端，分号和单引号均将焦点移到命令面板。每项在两个独立的默认 DECCKM 会话中取证。[11 个标点的 Windows 键位、Qt 事件与对端字节](../../research/ui/fixtures/2026-12-02-us-alt-oem.json)

TermForge 修复前的 Windows 11 工程包在两个独立私有桌面收到相同结果。通过默认 cmd 启动的子进程收到普通 `a` 和方向上。Alt+A、Ctrl+上和 Alt+上均无输入，Shift+上收到普通方向上的 `1b5b41`。Qt 向固定 ConPTY 写入的字节与子进程逐字节相同，每个静默按键之后的分隔键均送达。正式 Qt 回归核对方向键、Alt 文本和子进程收到的字节，Ctrl+Shift+F 另核对查找框获得与归还焦点。命令面板、地址栏、会话对话框及其他窗口绑定的本地功能仍待各自验收。[工程包来源及两端完整记录](data/r30-modified-keys-before.json) · [修改前的 Windows 回归](https://github.com/JavaZeroo/termforge/actions/runs/46889731387/job/143490235381)

原版两次实际前台窗口采样确认，左键从 (7,3) 移动到 (10,3) 时仍处于按住状态，WindTerm 发送 `CSI <32;10;3m`。用户选择让 TermForge 发送标准 SGR 的 `CSI <32;10;3M`，传统 Win32 程序据此在该格读到左键按住。正式 VT 子进程和 Win32 接收端分别由该窗口的真实系统手势驱动。带 1006 的十进制坐标覆盖到 (500,200)；未开 1006 时，固定源码接收端保留原版的八位坐标，见[高行列与拖动中扩宽](r28-mouse-reporting.md#固定-vt-输入端的单字节坐标)。[原版前台采样](https://github.com/JavaZeroo/termforge/actions/runs/46855213105/job/143369889532) · [正式产品、真实接收端与边界](https://github.com/JavaZeroo/termforge/actions/runs/46866387622/job/143408780703)

对旧格式另以官方固定包 1.25.260930003、`ENABLE_VIRTUAL_TERMINAL_INPUT` 和 `SetConsoleCP(CP_UTF8)` 启动真实控制台子进程。通过宿主管道发送含单字节 `84` 的 (100,3) 按下序列时，子进程 `ReadFile` 实际得到 `1b5b4d20efbfbd237c`。把该位置改发 `c284` 时，读到 `1b5b4d20c284237c`。两种输入均未在 UTF-8 应用端还原原版 Telnet 记录的单字节位置。正式 SGR 使用十进制 ASCII 坐标。[官方二进制与对应源码](../../third_party/conpty/manifest.json)

### 应用直接查询 DA1

以下是修订前的基线和诊断样本。正式入口的修订与复验见[启动握手与应用回复](r28-da1-startup-handshake.md)。

Windows 11 x64（26100.9711）上，两次从相同的 61 文件工程包启动默认 Qt 入口、原 cmd 和同一接收程序。每次使用独立的私有非输入桌面。接收程序用 `WriteFile` 在 (3,7) 查询光标位置，第二次在定位和光标查询之间增加一个 `ESC[c`。两次都启用控制台 VT 输入，通过 `ReadConsoleW` 记录到光标回复结尾的 ASCII 字节。观察器按实际传入随包 ConPTY 创建接口的匿名管道识别读写端，只记录 Qt 应用在这两个端点成功读写的字节。一次准备运行的私有 cmd 未找到接收程序，随后为两组正式采样设置了同一套私有 PATH 和 PATHEXT。[工程包构建与来源](https://github.com/JavaZeroo/termforge/actions/runs/46869214424) · [二进制身份、完整往返字节与回收](data/r28-primary-device-attributes.json)

两次启动均收到 `ESC[1t ESC[c ESC[?1004h ESC[?9001h`，Qt 在第一条命令之前没有写入字节。两次应用查询均完整出现在 Qt 读取的管道数据中。加入 DA1 的一组，Qt 仍只写入 `1b5b333b3752`，接收程序读回相同的六字节。WindTerm 2.7.0 两次直连 Telnet 对照多出 `CSI ?65;1;2;6;9;15;16;18;21;22;28;29c`。两个产品会话均自然退出 0，外层 Job 分别统计四个进程，活动数和强制终止数均为零。产品二进制绑定 `7e9af04`，源码复核到 `75ac08d` 的 DA1 分派、回复队列和固定 ConPTY 修订一致。本组没有向 ConPTY 注入 DA1 答复，后续有序查询不复用该基线。[原版字节](../../research/ui/fixtures/2026-11-27-device-queries.json) · [核心分派](../../experiments/core/terminal.hpp)

另用诊断宿主向同一固定 ConPTY 写入两组应用回复。保持启动静默时，应用第一次只收到 CPR，第二次收到 DA1 和 CPR。显式回答启动查询的对照中，两次应用回复均完整交付。[输入解析器的截获条件、真实读回与正式会话契约](r28-da1-startup-handshake.md)

## 备用屏缩放时的 Win32 尺寸事件

Windows 11 x64 10.0.26100.9711 的独立 Win32 子进程使用同一对 `termforge.7` 文件，创建标志均为 `0x58`。从 80×24 开始，主屏和备用屏分开，比较普通缩放入口及带原生映射的入口。先单列进入备用屏的 80×24 事件。缩放后逐条读 `WINDOW_BUFFER_SIZE_EVENT`，每次都查询 CSBI。等目标尺寸到达后发送 T、U、I，持续读取到第三个键。12 组各两轮，24 个 Job 均自然退出。每组两轮的事件和宿主记录逐字节相同。[环境、文件身份及全部记录摘要](data/r28-alternate-resize-events.json)

| 屏幕及目标 | 普通缩放 | 带映射的缩放 |
| --- | --- | --- |
| 主屏 60×12 | 60×24、60×12 | 60×24、60×12 |
| 备用屏 60×12 | 60×24、60×12 | 60×24、60×12、80×12 |
| 备用屏 100×30 | 100×30 | 100×30、80×30 |
| 备用屏 60×24 | 60×24 | 60×24 |
| 备用屏 80×12 | 80×12 | 80×12、80×12 |

备用屏 60×12 分别以 `ENABLE_WINDOW_INPUT` 及同时启用 `ENABLE_VIRTUAL_TERMINAL_INPUT` 验证。收到 80×12 事件时，实际活动缓冲区和视口均为 60×12。映射路径的 `UpdatePrimaryAfterResize` 在处理高度时让隐藏主屏保留源宽度，其 `ResizeScreenBuffer` 成功后又向共享输入队列发送隐藏屏的尺寸。修订版 `termforge.9` 保留隐藏主屏布局更新，伪控制台只有活动缓冲区在这一步发出尺寸事件。切回主屏时仍由原有切换路径通知应用。[固定源码修订](../../experiments/conpty/upstream/r29-native-map.patch)

独立对照的每轮三个按键均完整。MSYS DLL 的读取竞态由下节的独立证据判定。正式回归另在 Qt 创建的会话中逐条核对进入备用屏、缩小至 60×12、首次输入 TUI、恢复主屏文字、原生读回和自然退出。[子进程事件读取](../../src/qt/resize_fixture.hpp) · [Qt 端顺序与屏幕断言](../../src/qt/resize_smoke.cpp)

在 [`37fd6b4` 的正式 Windows 构建](https://github.com/JavaZeroo/termforge/actions/runs/48916143911/job/150443509103) 中，`qt_win32_resize_compat` 在备用屏 80×24 缩到 60×12 后只收到 60×24、60×12 两条通知。子进程依次收到 T、U、I，切换后原主屏恢复，退出码 37，Job 活动进程为零。原有三个网格的 Win32 API、`qt_cpp_resize` 与原生映射检查也通过。这些结果仅验证 Win32 应用，Vim 9.1 原 DLL 的编辑中缩放仍要独立验收。

另在只修改测试和工作流的 [`8fa3e84` 诊断](https://github.com/JavaZeroo/termforge/actions/runs/48916327003/job/150444136923)中启动十次原版 Vim。第 2、6、10 次在发送 TUI 之前，映射和 `1;14R` 已到达，但最后一行仍是 `~`，没有重绘插入模式状态栏。其余七次显示完整的 `TF_CANDIDATE_TUI`，却因固定尺寸断言未包含这条缩放查询的回复，在保存前停止。该轮无法据此判定丢键，也未完成保存和恢复验收。[诊断追加的查询及重绘检查](https://github.com/JavaZeroo/termforge/commit/a62cdf7)

## 原 DLL 缩放的责任边界

[编辑中缩放的独立检查及超时取证](r28-vim-resize-waits.md)记录查询、网格、实际首键、写盘和返回主屏。固定尺寸动作及原生 Win32 通知各自验收。

在 Windows 11 的独立运行库诊断中，MSYS 一个线程 Peek 到 resize 事件，释放输入锁发送 SIGWINCH，另一个线程读走该事件。第一个线程恢复后按旧数量调用 Read，实际消费了后到的首键。录得的 `read(0)` 从第二个字节开始。托管 Qt 的缩放失败保留其传输和网格证据。Win32 的 Peek 只读取当前记录，后续 Read 从届时的队首取记录。这两次调用之间并无记录预留。此处的快照有效性由 DLL 内持锁和消费的代码管理。[失败的调用顺序](vim-msys-input-boundary.md) · [固定源码](https://github.com/git-for-windows/msys2-runtime/blob/2e2ef940151485490aff0c7b00c00965ef7a71a4/winsup/cygwin/fhandler/console.cc#L1488) · [PeekConsoleInput](https://learn.microsoft.com/en-us/windows/console/peekconsoleinput) · [ReadConsoleInput](https://learn.microsoft.com/en-us/windows/console/readconsoleinput)

研究修订先在锁内消费已处理前缀，再释放锁发送信号。同源码未修补重建复现，修补后原方法四轮通过，DLL 哈希随之改变。仅升级到 MSYS 3.6.10 和整包升级到 Git for Windows 2.56.1/Vim 9.2 均另有失败样本。用户已允许[限定的尺寸清理确认](../adr/0009-r2-scope-decisions.md)，在固定调用次序下会改变一次读取的可观察结果。按键重发、等待时间或偶然通过无法证明应用收到了原输入。[同源码对照](vim-msys-runtime-prototype.md) · [用户保留的原 DLL 合同](https://github.com/JavaZeroo/termforge/issues/28)

#27 的屏幕切换和 #29 的尺寸回归已进入正式 Qt 套件。与 #30 的联合动作已覆盖上述 UTF-8 Vim 粘贴；Vim 编辑中缩放的流水线继续使用原 DLL 合同。最终开发包按 #35 另行复验。[正式 Qt 同提交回归](https://github.com/JavaZeroo/termforge/actions/runs/46847724338/job/143344192429)

固定 80×24 的原 DLL 曾在编辑检查出现一次意外回复，当次日志没有保存不匹配的字节。修订的观测器会在失败时记录子进程输出和实际写入。使用同一观测器，托管 Windows 串行重放 36 次，本机 Windows 11 在独立 Job 中重放 120 次，其中 24 次改变 Qt 测试按键间隔。全部写出预期的 17 字节文件，主屏恢复，原 cmd 计算得到 750。这批实际观测到两种用户键与回复的交错顺序，断言逐项验证每条回复。这批未重现原事件，未查明其成因。原 DLL 的编辑中缩放与首键仍由 #28 单独跟踪。[环境、逐种字节轨迹与原失败](data/r28-vim-fixed-grid-replies.json)

随后另一次固定 80×24 的托管重复在第 3 轮捕获了此前缺失的端点。在第 5 条回复后，测试向 Vim 发送了 `i`。应用输出里先把光标定位到 (1,1) 并查询，之后又发 `CSI 3;1H`、BEL、十个终端能力查询（DCS）和最后一条 `CSI 6n`。期间没有将光标移回 (1,1) 的命令。Qt 实际写回的 `CSI 3;1R` 与该轮收到的光标请求一致；固定期望 `CSI 1;1R` 的测试误报。该轮已在网格读到完整编辑内容，但在保存前停止。最初未留字节的失败仍无法归因。[原始作业](https://github.com/JavaZeroo/termforge/actions/runs/46890272654/job/143492172940) · [最后两个请求间的完整字节及实写](data/r28-vim-fixed-grid-replies.json)

在同一套经哈希核对的 30 文件工程包上，一次本机成功编辑同时记录了真实管道读写。第 4 个 CPR 前，显示光标与 `CSI ?4m` 之间有 BEL。随后 Vim 定位到 (1,1)，发送十条 XTGETTCAP、光标样式查询 `DCS $q SP q ST` 和闪烁模式查询 `CSI ?12$p`。第 5 个 CPR 的实写是 `CSI 1;1R`。这轮保存的文件逐字节正确，退出后原 cmd 返回 750。[同轮完整控制区间、输入、保存与进程回收](data/r28-vim-fixed-grid-replies.json)

正式用例先核对前五条固定回复（含 DA2），再从已核对的第 4 个 CPR 追踪到第 5 个 CPR。绝对定位会更新预期行列；响铃与上述能力查询保留当前位置。遇到未识别的控制流，测试会报错并记录本轮输出。持久回放分别核对托管和本机两种光标位置与实际交错输入。

### 插入模式首键与调整尺寸后的首键

Windows 11 的[同构建离屏记录](data/r35-qt-product-verification.json)使用 Git for Windows 2.46.0 的 Vim 9.1 和原 MSYS DLL。固定 80×24 进入，调节字号和缩小窗口各十个独立 Job。两组都核对 `iTF_CANDIDATE_TUI` 的全部按键、回复顺序、17 字节文件和原 cmd 的 750。每轮 Job 中五个进程全部退出。解压包的入口和独立测试程序分别取证。

`i` 使 Vim 进入插入模式。它与启动查询交错。DA2 后还有两条 `CSI 1;1R`，按 `i` 之前已收到几条分组。

| 操作 | 0 条 | 1 条 | 2 条 |
| --- | ---: | ---: | ---: |
| 调节字号 | 0 | 7 | 3 |
| 缩小窗口 | 1 | 8 | 1 |

缩窗第 3 轮在 `CSI >65;330;0c` 之后先写 `i`，再写这两条回复。这轮的 `i` 比先前两种轨迹都早。[测试程序](../../src/qt/vim_test.cpp)逐条匹配回复并分别检查键入文字，未要求 `i` 晚于某一条回复。

缩窗后检验的是另一个按键。Vim 已重绘 60×12 后，首个 `T` 必须出现在 `CSI 1;14R` 之后，且仅出现一次，后接 `UI`。这部分顺序在十轮中相同。三个启动时序都没有放宽缩窗后的首键检查。对五条不同的记录分别删去 `i`、重复 `i`、替换首条光标位置、删去一条回复、在头部或尾部加字节，独立复核均拒绝这六种改动。

同次托管构建的 26 轮 Vim 编辑中，`i` 在最后一次启动回复之前到达 23 次，之后 3 次。固定粘贴首轮的末次启动回复为 `CSI 3;1R`。本次复核先比对 [既有托管输入](data/r28-vim-fixed-grid-replies.json) 的 `fixed_grid_recurrence.checked_outbound_input_hex`。粘贴前每个字节都相同，紧接一对括号标记及 UTF-8 的“中-Z”。其余 25 轮的末次回复为 `CSI 1;1R`。程序按本轮实际输出核对位置。此前失败轮没有完成保存退出，这次首轮的文件为 22 字节，已回到原 cmd。

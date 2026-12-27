# C++ / Qt 本地终端

Windows x64 的正式配置使用自主 C++ 核心、Qt Widgets 和随包固定源码修订的微软 ConPTY。`TERMFORGE_BUILD_QT_SHELL=ON` 启用 Qt 构建，产品入口为 `termforge_qt_shell.exe`。R2 交付范围为本地终端基础与已知差异清单，最终包仍待验收。 [产品配置与差距](../../docs/FEATURES.md) · [R2 验收](../../docs/milestones/R2-local-terminal.md)

| 功能 | 当前入口和固定验证 |
|---|---|
| cmd 标签 | `+` 新建标签，可切换和独立关闭。初始网格为 80×24，按可用区域调整。收到关闭操作后等待自有会话回收，无法验证回收时报告失败。有限八会话的接收隔离、关闭及回收采用真实子进程与离屏 Qt 事件。 [会话证据](https://github.com/JavaZeroo/termforge/blob/1f8bf759a051f8c5872359ccb5433873666e2dde/experiments/shell/results/2026-11-08-qt-eight-session-isolation/README.md) |
| 历史 | 滚轮、`Ctrl+Shift+Home/End` 和 `QScrollBar` 按源行锚点浏览。滚轮使用 Windows 的行数或按页设置，查询失败时回退 3 行。 [阅读锚点](https://github.com/JavaZeroo/termforge/blob/1f8bf759a051f8c5872359ccb5433873666e2dde/experiments/shell/results/2026-11-05-qt-history-anchor/README.md) · [系统滚轮](https://github.com/JavaZeroo/termforge/blob/1f8bf759a051f8c5872359ccb5433873666e2dde/experiments/shell/results/2026-11-05-qt-wheel-native/README.md) · [滚动条](https://github.com/JavaZeroo/termforge/blob/1f8bf759a051f8c5872359ccb5433873666e2dde/experiments/shell/results/2026-11-07-qt-history-scrollbar/README.md) |
| 字体 | 当前会话用 Ctrl+- 缩小、Ctrl+= 放大，或使用终端菜单的 Zoom Out 和 Zoom In。每次 1 pt，从 11 pt 最多下降九档。预编辑期间按这两个组合键保留字号。[原版、实际网格与 Vim](../../docs/research/r30-font-zoom.md)。单屏 96 DPI [原生复验](../../docs/research/r155-qt-font-zoom.md)。 |
| 选择与复制 | 左键正反拖选、跨历史有界自动滚动，`Ctrl+Shift+C`、`Ctrl+Insert`、`Shift+Delete` 或上下文菜单 Copy 有界写入 `CF_UNICODETEXT`。选区与显示页通过 `ViewMapping` 对应到源行。 [选区迁移](https://github.com/JavaZeroo/termforge/blob/1f8bf759a051f8c5872359ccb5433873666e2dde/experiments/shell/results/2026-11-06-qt-selection-migration/README.md) · [自动滚动](https://github.com/JavaZeroo/termforge/blob/1f8bf759a051f8c5872359ccb5433873666e2dde/experiments/shell/results/2026-11-07-qt-selection-autoscroll/README.md) · [系统复制](https://github.com/JavaZeroo/termforge/blob/1f8bf759a051f8c5872359ccb5433873666e2dde/experiments/shell/results/2026-11-06-qt-system-copy/README.md) |
| 粘贴 | `Ctrl+V` 向程序发送 `16`。`Ctrl+Shift+V`、`Shift+Insert` 或上下文菜单 Paste 读取系统剪贴板并绑定发起会话。传输有界，多行先确认。固定 hosted Windows QPA 样本核对了占用/重试及多行取消/确认的真实接收字节，历史失败按原源码保留。 [系统粘贴](https://github.com/JavaZeroo/termforge/blob/1f8bf759a051f8c5872359ccb5433873666e2dde/experiments/shell/results/2026-11-06-qt-system-paste/README.md) · [多行对照](https://github.com/JavaZeroo/termforge/blob/1f8bf759a051f8c5872359ccb5433873666e2dde/experiments/shell/results/2026-11-06-qt-system-paste/attempt-ledger.md) |
| 应用清屏 | `CSI 2 J` 将主屏截至最后一个非空格字符的行移到历史，保留光标。`CSI 3 J` 只清除历史。`CSI ? Ps J/K` 跳过受保护的字形。[擦除与原版差异](../../docs/research/r30-display-erase.md) |
| Find | `Ctrl+Shift+F` 或[终端菜单的 Find...](../../docs/research/r30-terminal-keys.md#本地-shell-的菜单全选与查找)打开有界字面量查询。微软拼音下若快捷键未打开，可[用鼠标点击菜单项](../../docs/research/r30-find-grid.md#用鼠标打开查找)或[切换至英语（美国）键盘重试](../../docs/research/r30-find-grid.md#查找快捷键与输入语言)。主屏按[面板所占高度](../../docs/research/r30-find-grid.md)调整应用网格，备用屏仅裁剪视图。Enter 和 Shift+F3 向前文查，Shift+Enter 和 F3 向后文查。Esc 关闭时保留可复制的当前命中，`Alt+F3` 和 `Alt+Shift+F3` 在终端焦点下继续前后查找。限制为 4096 字节、1024 个结果，默认忽略 ASCII 大小写。查找高亮覆盖整格，[复制只取命中的原文](../../docs/research/r30-unicode-cell-width.md#历史中的表情重排与字节选区)。 [Find 回归](https://github.com/JavaZeroo/termforge/blob/1f8bf759a051f8c5872359ccb5433873666e2dde/experiments/shell/results/2026-11-06-qt-find/README.md) |
| 应用鼠标 | 实时网格中，1000 上报按下与松开，1002 另上报按住时跨格移动，1003 再加未按住时的移动。支持左键、指定 Shift／Alt／Ctrl 组合和无修饰垂直滚轮。1006 选择十进制 SGR，否则固定 VT 路径发送单字节坐标，最大 223。默认与清除跟踪后仍可本地拖选。[端点和差异](../../docs/research/r28-mouse-reporting.md) |
| 键盘、文字与 IME | 支持基础导航键、F1–F12 及固定单修饰组合。`Ctrl+L` 清屏，`Ctrl+T` 预留下一组合键，管理命令尚未实现。`Shift+F10` 打开当前终端菜单。[按键字节及差异](../../docs/research/r30-terminal-keys.md)。Ctrl 配合 A–K、M–S、U–Z 发送单个控制码（[原版对端记录](../../research/ui/fixtures/2026-12-01-control-letters.json)）。支持限定 Unicode 文本传输与 16 色/部分样式绘制。IME 预编辑只在界面显示，提交后才发送 UTF-8，取消或失焦清理预编辑。 [键盘/文本](https://github.com/JavaZeroo/termforge/blob/1f8bf759a051f8c5872359ccb5433873666e2dde/experiments/shell/results/2026-10-29-qt-unicode-input/README.md) · [离屏绘制](https://github.com/JavaZeroo/termforge/blob/1f8bf759a051f8c5872359ccb5433873666e2dde/experiments/shell/results/2026-11-04-qt-unicode-presentation/README.md) · [固定微软拼音](https://github.com/JavaZeroo/termforge/blob/1f8bf759a051f8c5872359ccb5433873666e2dde/research/ui/results/2026-10-30-qt-ime-fixed-pinyin/README.md) |

`PageUp/PageDown` 仍按应用导航键处理。历史翻页键映射、其他 shell、分屏及工作区恢复仍待迁移。历史页粘贴回底的组合场景仍待核对。Qt 的各项定向测试和历史 IME 观察按运行身份记录。[单屏 96 和 144 DPI](../../docs/research/r35-single-display.md)在两台独立托管机用同一 ZIP 复核。Windows 11 上这份 ZIP 只测了 96 DPI 非输入桌面，完整输入法和长期稳定性仍未验证。

## 构建与运行

先构建[固定 ConPTY 文件对](../../third_party/conpty/README.md)，按[Qt 依赖说明](../../third_party/qt/README.md)准备 Qt 6.10.3 / MSVC 2022 x64 qtbase 和固定 app-local CRT。以下从仓库根目录执行。

```powershell
cmake -S . -B build/qt-cpp -G "Visual Studio 17 2022" -A x64 `
  -DTERMFORGE_BUILD_QT_SHELL=ON -DBUILD_TESTING=ON `
  -DTERMFORGE_BUILD_CANDIDATE_ADAPTER=OFF `
  "-DQt6_DIR=$PWD/local/qt-build-deps/qt/lib/cmake/Qt6" `
  "-DTERMFORGE_CONPTY_BACKEND_DIR=$PWD/local/qt-build-deps/conpty" `
  "-DTERMFORGE_MSVC_RUNTIME_DIR=$PWD/local/qt-build-deps/crt"
cmake --build build/qt-cpp --config Release --target termforge_qt_shell qt_cpp_shell_smoke qt_cpp_resize_smoke
./build/qt-cpp/qt-bin/Release/termforge_qt_shell.exe
ctest --test-dir build/qt-cpp -C Release -R '^qt_cpp_(shell|resize)$' --no-tests=error --output-on-failure
```

启用 Qt 时默认使用固定源码 ConPTY。配置和构建都会核对文件对、许可及 NOTICE，运行时从程序目录旁的 `conpty-backend/` 校验和加载。正式 Qt 会话要求 `ConptyCreatePseudoConsoleWithOrderedQueries`，缺少该入口会报告具体符号并终止启动。旧官方包通过独立 ConPTY 诊断工具直接对照。固定依赖路径缺失或校验失败时构建报错。 [启动与应用 DA1](../../docs/research/r28-da1-startup-handshake.md) · [焦点查询与回复顺序](../../docs/research/r28-focus-mode-query.md) · [固定源码与产物清单](../../third_party/conpty/source-revision.json) · [专用 CI](../../.github/workflows/qt-cpp.yml)

生成工程 staging 并核对文件身份。

```powershell
python -m tools.stage_qt_product stage `
  --bin-dir build/qt-cpp/qt-bin/Release `
  --dependencies local/qt-build-deps `
  --dependency-summary local/qt-build-preparation.json `
  --out local/qt-product-staging `
  --summary local/qt-product-staging.json
python -m tools.stage_qt_product verify --staging local/qt-product-staging
cmake --build build/qt-cpp --config Release --target qt_archive_observer qt_archive_grid
python -m tools.smoke_qt_archive local/qt-product-staging `
  --observer build/qt-cpp/bin/Release/qt_archive_observer.exe `
  --grid-observer build/qt-cpp/bin/Release/qt_archive_grid.exe `
  --save-archive local/TermForge-R2-verified.zip
```

最后一步在专用非输入桌面运行解压后的原入口，检查双 cmd、退出、主动关闭和三个损坏副本。独立的 Windows UI Automation 客户端只检查指定产品窗口中确实可见的错误文字，不随包交付。没有本机构建环境时，省略 `--observer` 可使用系统 PowerShell 辅助程序。两种方式都限制在独立 Job 内，观察进程上限 15 秒，查找文字上限 5 秒。指定 `--save-archive` 时，只在全部检查通过后保留实际测试过的 ZIP，目标必须是 staging 外的新文件。这是本地工程验证包，未做公开发布。

ZIP 按路径排序，成员时间取源码提交的 UTC 时间，不使用压缩算法。另一台测试机可以使用 `--expected-archive-sha256 <构建机的整包摘要>` 要求在启动前精确匹配。无 SDK 时用 `qt_candidate_transfer restore --archives` 从哈希固定的归档还原同一构建。[还原命令](../../third_party/qt/README.md#将同一次构建转到-windows-11-验证) · [工程包验证与限制](../../docs/research/r35-engineering-archive.md)

传入 `--grid-observer` 会额外启动一次完整双标签测试。独立的控制台客户端只放在这次运行的私有测试目录。记录实际监视器矩形与窗口 DPI，从客户区色条测量单元格，在两次窗口调整与两次切回中核对中英文、组合重音两侧的空白、右下角光标、子进程尺寸、CPR、窗口焦点、SGR 鼠标命中和目标键。隐藏页分别查询尺寸并记录实际值。使用受控窗口消息与 `PrintWindow`，物理输入、IME 和实际呈现保持未测。未传入该参数时没有这组证据。

在 96 DPI 的固定测试配置中，先用 `tools/prepare_vim_test.ps1` 准备测试专用 Vim。在同一条解压检查命令上增加 `--grid-observer` 指定的程序和 `--vim-fixture local/r28-vim/fixture`，会用原 cmd 标签启动固定 Vim 和系统 More，检查网格、窗口内容、文件字节与主屏恢复。Vim 及测试程序不随产品包分发。`--hosted-interaction` 仅供本项目的一次性 GitHub Windows 运行器。它在单独的前台实例中使用 Windows SendInput 和系统剪贴板，检验清屏历史、跨标签括号粘贴、首键与应用交互。`qt_pinyin` 为可选 CI 输入，使用运行器已有的微软拼音组件验证八个标签的独立接收器。同时启用 `windows_verification` 时还会在第二台临时运行器上验证解压后的正式入口。该检查只对这一测试进程启用 Qt 输入法事件日志，使用独立控制台实读来判断提交、取消和切换的实际结果。[拼音交叉](../../docs/research/r30-hosted-pinyin.md) · [固定 TUI](../../docs/research/r28-application-matrix.md) · [剪贴板与快捷键](../../docs/research/r30-terminal-keys.md)

解压后先阅读根目录的 `README.zh-CN.md`。指南与能力矩阵都从所选 Git 提交直接生成，由 v3 清单校验。v2 旧候选仍可核对已有文档。可离线打开根目录的 `FEATURES.md` 查阅当前 Qt 功能及已知差异。它取自工程候选源码提交的能力矩阵，仓库内的文档链接固定到该提交，历史证据保留原出处。staging 同时核对固定 Qt SDK、ConPTY、CRT、字体、说明文档、逐文件哈希及许可证据。对应源码与替换条件审查、干净机器运行和 R2 最终包验收仍须完成。[能力矩阵](../../docs/FEATURES.md) · [文件清单](../../packaging/qt-product/manifest.json) · [Qt 部署与许可](../../third_party/qt/README.md#产品-staging-与部署边界)

## 独立验证面

会话模型在 Qt 线程处理 Parser/Screen，ConPTY 读写通过有界队列。自然退出等待进程、输出排空和解析结束，关闭路径独立核对 Job 回收。基础 smoke 覆盖真实 cmd 输入输出、标签新增/切换/关闭、启动错误与可用区域引发的 resize。窗口尺寸、核心尺寸、transport 完成与真实 child 确认分别记录。 [基础会话](https://github.com/JavaZeroo/termforge/blob/1f8bf759a051f8c5872359ccb5433873666e2dde/experiments/shell/results/2026-10-28-qt-tabs/README.md) · [基础 resize](https://github.com/JavaZeroo/termforge/blob/1f8bf759a051f8c5872359ccb5433873666e2dde/experiments/shell/results/2026-10-29-qt-resize/README.md)

固定源码 ConPTY 按原输出流报告尺寸版本、实际原生网格搬移及软换行。Qt 应用实际重排后继续解析，另以保留文档投影生成显示、光标和命中位置。固定修订已在原样六阶段、真实 Win32 读写及与视口同缓冲深度的 WindTerm 本地 Shell 四阶段完成核对。早期官方包的失败、不同缓冲深度及直接 Telnet 的差异各按样本记录。更广尺寸、持续输出交叉、应用兼容与完整 reflow 仍待验证。 [固定对照](https://github.com/JavaZeroo/termforge/blob/1f8bf759a051f8c5872359ccb5433873666e2dde/experiments/shell/results/2026-11-25-bcd-native-depth/same-source-ab.md) · [历史早期失败](https://github.com/JavaZeroo/termforge/blob/1f8bf759a051f8c5872359ccb5433873666e2dde/experiments/shell/results/2026-11-05-qt-resize-divergence/README.md) · [保留策略](../../docs/adr/0010-bounded-resize-retention.md)

专用 CI 的固定源码构建、Qt 离屏回归和 hosted Windows 剪贴板用例独立记录。原生 IME、实际呈现和受控合成事件各用自己的验证身份。历史亮带几何无法确认窗口身份。当前[托管微软拼音检查](../../docs/research/r30-hosted-pinyin.md)另行核对实际命中窗口的进程、窗口类、可见状态及位置。 [CI 当前入口](../../.github/workflows/qt-cpp.yml) · [IME 历史几何](../../docs/research/qt-ime-candidate-panel-reference-2026-11-01.md) · [证据索引](../../docs/EVIDENCE.md)

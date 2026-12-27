# 随包固定微软 ConPTY

Windows 本地 Shell 的产品路线已按 [ADR-0007](../../docs/adr/0007-bundled-microsoft-conpty.md)确认采用随包固定微软 ConPTY。本目录只保存来源、身份及完整 MIT 许可，DLL/EXE 保留在本地受控目录，不提交到源码仓库。

## 正式文件对与复建

Qt 正式入口使用 [source-revision.json](source-revision.json) 固定的源码、补丁和工具链配置。补丁让宿主记录右边界换行以及实际执行的重排，并在输出流中按序交付尺寸版本和单元格迁移。正式 Qt 还要求宿主在应用查询位置交付带会话标识的焦点模式快照。[焦点查询合同](../../docs/research/r28-focus-mode-query.md) 旧官方包供独立诊断对照。 [补丁](../../experiments/conpty/upstream/r29-native-map.patch) · [行为对照](https://github.com/JavaZeroo/termforge/blob/1f8bf759a051f8c5872359ccb5433873666e2dde/experiments/shell/results/2026-11-25-bcd-native-depth/same-source-ab.md)

Windows x64 复建原生文件对需要 PowerShell 7、Visual Studio 2026 v145 和 Windows SDK 10.0.26100.0。在仓库根目录执行以下命令，新建两个专用 checkout。构建脚本会在 Terminal checkout 应用补丁。

```powershell
git -c core.autocrlf=false clone --no-checkout --filter=blob:none https://github.com/microsoft/terminal.git local/conpty-upstream
git -C local/conpty-upstream -c core.autocrlf=false checkout --detach dc8ae365847d41f62d1ebca93815bb00959bc12f
git -c core.autocrlf=false clone --no-checkout https://github.com/microsoft/vcpkg.git local/conpty-vcpkg
git -C local/conpty-vcpkg -c core.autocrlf=false checkout --detach 927f62e4b8838bd7e441e9c45103a16ffd75007e
pwsh -NoProfile -File experiments/conpty/upstream/build_r29_map.ps1 -Source local/conpty-upstream -Vcpkg local/conpty-vcpkg -Out local/conpty-source-build -CandidateOnly
python -m tools.prepare_qt_build --conpty-pair local/conpty-source-build/candidate-pair
```

准备脚本核对源码、补丁、许可、NOTICE 和双文件实际哈希，并生成这次构建的固定清单。CI 在同一作业构建与验证文件对。原生源码、构建输出和准备目录均保存在忽略的 `local/` 下。本地 Qt SDK、CRT 及应用构建参数见 [Qt 复建说明](../qt/README.md)。

根构建将 `TERMFORGE_CONPTY_BACKEND_DIR` 设为准备目录下 `conpty/` 的绝对路径。配置和每次构建都核对双文件、MIT 许可和 NOTICE，再部署至程序旁的 `conpty-backend/`。运行时 `Backend::for_qt_product()` 以编译时绑定的哈希查验文件对，并加载有序焦点查询创建接口和有序重排接口。后端模块在 create/resize/close 期间保持加载。正式 Qt 使用 Console 字宽和固定宿主的组合标记存储，共同创建标志为 `0x58`。

修订版 `termforge.2` 在进入备用屏时将原生光标移至该页起点。备用屏宽度变化时同步限制保存的主屏列，保留隐藏正文直到返回时按实际宽度裁剪。两种返回顺序的固定样本均检查下一字符的写入位置。[WindTerm 对照](https://github.com/JavaZeroo/termforge/blob/1f8bf759a051f8c5872359ccb5433873666e2dde/research/ui/results/2026-11-02-resize-frame-reference/README.md#2026-11-25-补充主屏保存格超出新宽度)

修订版 `termforge.3` 也在备用屏缩短时限制保存行，随后增高仍保留该行。原生子进程在返回主屏后写入，两种返回顺序都用 Win32 单元格读取和实际 DSR 回复核对。[高度对照](https://github.com/JavaZeroo/termforge/blob/1f8bf759a051f8c5872359ccb5433873666e2dde/research/ui/results/2026-11-26-saved-row/README.md)

修订版 `termforge.4` 在备用屏 RIS 后保存主屏光标，并随窗口缩小限制其行列。首次显式返回恢复该位置。[原版与 Win32 写入对照](https://github.com/JavaZeroo/termforge/blob/1f8bf759a051f8c5872359ccb5433873666e2dde/research/ui/results/2026-11-26-ris-resize/README.md)

修订版 `termforge.5` 修复了备用屏 RIS 切回主屏时再次清掉主屏正文的问题。主屏自身执行 RIS 仍清除内容。[原生读回与用户决定](../../docs/research/r334-ris-content.md)

修订版 `termforge.6` 通过创建方的私有信号管道建立会话标识，把应用查询时的焦点模式交给同一条有序回复队列。[原版行为和固定接口](../../docs/research/r28-focus-mode-query.md)

修订版 `termforge.7` 将同一格的组合标记保存在原生行，按物理列重排。正式 Qt 在 Console 字宽 `0x18` 上启用 `0x40`，底字保留每格 16 个标记名额，同一行再共享 4080 个。额度用完后下一个标记独占一列。Win32 原生格提供可表示的 BMP 底字及宽格属性。固定源码构建会校验项目共用的标量宽度表、容量和 UTF-16 转换头。为检查多个满额源行重排后的整行文字、偏移和覆盖，可向上述构建脚本传入 `-VerifyMarkRows`。[固定回放与 Win32 读回](../../docs/research/r30-win32-mark-readback.md)

修订版 `termforge.8` 在同一 `0x58` 路径上保留行首没有底字的可见组合标记。原生行保存原始标量，Qt 仅在绘制时提供空白底字。UTF-8 和 UTF-16 分别经 `WriteFile` 和 `WriteConsoleW` 核对。[行首与编辑后的附着规则](../../docs/research/r30-edit-mark-attachment.md)

修订版 `termforge.9` 在移动字符前按原行定位 DCH 的两个边界，防止复制孤立尾格时覆盖删除位置以前的文字。更新备用屏尺寸时，伪控制台在缓冲区缩放完成后只报告活动屏的尺寸，隐藏主屏仍按保留的源宽度更新高度。[DCH 对照](../../docs/research/r30-wide-character-edits.md#dch-的两个删除边界) · [独立尺寸事件对照](../../docs/research/r28-application-matrix.md#备用屏缩放时的-win32-尺寸事件)

`termforge.10` 起，Qt 创建入口使用 `ConptyCreatePseudoConsoleWithOrderedQueries`，对应用 DA1 和焦点查询保持输出顺序。`termforge.11` 同步 Unicode 15 选择符宽度。`termforge.12` 起，在已映射的备用屏上可确认已知光标。`termforge.13` 的尺寸清理识别仍漏掉真实 MSYS 的同值模式设置，`termforge.15` 按实测容量及输入模式收紧。`termforge.14` 另为旧式鼠标坐标保留八位值。`termforge.16` 区分实际查询和会被宽松解析为零的其他参数形式。`termforge.17` 在同一输入队列同步 Ctrl+L、主屏历史和原生光标。`termforge.18` 校准区域指示符及白旗的[原生列位置](../../docs/research/r30-unicode-cell-width.md#原生光标与后缀列)。`termforge.19` 在[重排映射](../../docs/research/r30-find-grid.md#缩放时的空行和背景)保留随属性转移的空格。[查询与参数边界](../../docs/research/r28-da1-startup-handshake.md) · [清屏对照](../../docs/research/r30-terminal-keys.md)。版本、补丁、来源及参与编译的头文件分别由 [source-revision.json](source-revision.json) 和[固定构建脚本](../../experiments/conpty/upstream/build_r29_map.ps1)核对。[应用输入](../../docs/research/r28-application-matrix.md) · [尺寸竞争与限制](../../docs/research/r28-vim-resize-waits.md)

## 官方包对照

`-DTERMFORGE_CONPTY_SOURCE_BUILD=OFF` 启用 `Microsoft.Windows.Console.ConPTY 1.25.260930003` 的独立诊断配置。正式 Qt 会话启动要求源码修订版专用入口。按 [manifest.json](manifest.json) 的 URL 获取归档并核对大小和 SHA-256，只保留指定的 `conpty.dll` 与 `OpenConsole.exe`。双文件须来自同一归档。清单中的 `experimental`、`default_backend` 和 `supported_client_platforms_verified` 记录该包当时的集成状态。系统 ConPTY 也保留为独立诊断对照。

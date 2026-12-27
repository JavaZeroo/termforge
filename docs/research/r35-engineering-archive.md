# Windows x64 工程 ZIP 的身份与验证

入口为根目录的 `termforge_qt_shell.exe`。完整解压到新目录后按[随包说明](../../packaging/qt-product/README.zh-CN.md)试用。该程序提供本地 cmd 标签。配置源、字体、第三方文件和已知限制分别由 `product-manifest.json`、`THIRD-PARTY-NOTICES.txt`、`QT-THIRD-PARTY-NOTICES.txt` 和 `FEATURES.md` 随包标识。未签名，未对外发布。旧 Alpha 的 `termforge_shell.exe`、Win32 布局文件、系统 ConPTY 和 Alacritty 参考程序均不属于这个产品包。

## 从源码到同一份可执行文件

1. 按 [固定工具链与依赖准备](../../src/qt/README.md#构建与运行)在干净源码上构建。产品为 Windows x64 Release、Visual Studio 2026 的 v143 工具集、Qt Widgets 6.10.3 和独立构建的[固定微软 ConPTY](../../third_party/conpty/source-revision.json)。[工作流](../../.github/workflows/qt-cpp.yml)另行构建两个测试观察器。清单记录源码提交、树、文件角色、字节数及 SHA-256。拒绝开发覆盖用于候选转移。
2. 手动工作流的 `windows_verification` 保留项目及固定后端子集一天。Qt 和 CRT 由接收方从各自固定归档取回。`--archives` 使用 CMake 读取归档，仅提取合同指定的 Qt DLL 和插件，CRT 只解包。还原时校验独立取得的提交、清单和每个文件。缓存已备齐时可加 `--offline`。[命令与来源](../../third_party/qt/README.md#将同一次构建转到-windows-11-验证)
3. [打包逻辑](../../tools/qt_candidate_transfer.py)按相对路径排序，以提交的 UTC 时间写入固定属性的存储型 ZIP。这样，解压再还原时的文件时间戳和不同 zlib 版本都不参与结果。打包前和解压后分别校验整棵树。对照原构建时指定 `--expected-archive-sha256`，哈希不符会在任何应用启动前中止。不同编译产生的二进制不要求相同。
4. [解压检查](../../tools/smoke_qt_archive.py)从有空格的新目录启动正式入口，给它独立的工作目录和测试环境，`PATH` 限制到 System32 和按需使用的临时观察器目录。核对进程确实从本包加载 `conpty.dll`、Qt Core/Gui/Widgets、`platforms/qwindows.dll`、`vcruntime140.dll`、`vcruntime140_1.dll`、`msvcp140.dll`、`msvcp140_1.dll` 和 `msvcp140_2.dll`，并逐个核对两个 cmd 对应的固定 `OpenConsole.exe`。
5. 自然退出时第二个 cmd 返回 23，第一个返回 37，产品返回 37。关闭窗口时两个子进程由各自 Job 以 91 回收，入口返回 0。缺失字体、缺失后端主机及改动 DLL 使用不同副本，独立 UI Automation 客户端核对看得见的错误提示及窗口归属。所有权、EOF 和退出码分别记录，清理后的零残留不抵消应用超时。

## 客户区与交互

[网格观察器](../../tools/qt_archive_grid.cpp)运行在默认入口新建的两个 cmd 内。用实际缓冲区、视口、右下角光标报告及印在客户区的色块推算单元格大小，按该位置输入并核对真实读取。测试涵盖缩小、还原、后台尺寸和重新激活。私有非输入桌面只对自有窗口投递消息，PrintWindow 只采样被测窗口。物理桌面的合成时间未测。

一次性托管 Windows 运行器才允许 `SendInput` 及系统剪贴板。第二页主屏清空后，回到历史拖选 `A中é|Z`，核对剪贴板拥有者和序号，再粘贴到第一页。子进程须收到一对括号、精确正文及随后的句点。[原版 Vim 与 More](r28-application-matrix.md)还分别核对保存在临时目录里的文件、还原后的主屏、96 行分页内容和回到原 cmd 计算得到的 750。

在[早期观察器](https://github.com/JavaZeroo/termforge/actions/runs/52066270359/job/160990472298)中，Vim 在 60×12 退出后，设置窗口尺寸就立即启动 More。第 12 行已经是分页提示，未观察到 24 行首屏。同样的[失败](https://github.com/JavaZeroo/termforge/actions/runs/52065587697/job/160988324359)单列保留。现在先等同一控制台的缓冲区和视口都达到 80×24，才进入分页。第二页产生历史，滚动条占用横向空间。在本机观测到原宽度可显示 78 列，直接减去 20 格只有 58 列。现在按共享控制台测得的实际列数调整，并等视口和缓冲区同时到达 60×24。尺寸探针不改变输入模式，不取走应用事件。

[八个真实 cmd 与默认入口的字形](r35-eight-receivers.md)在另一个固定 ZIP 上测试。`--eight-tabs` 增加独立入口。六个额外接收端在两页交互前后都须返回准确的光标报告，再按各自首键和退出身份核对。另用 60 个查询位置、三种配色检查实际的文本区域与左右相邻字符。

## 同一份 ZIP 的三次核对

下表是早期 96 DPI 的三处检查。后续工作流在原构建之外另用**两台**托管机，分别测试单屏 96 和 144 DPI。本机继续在 96 DPI 的自有非输入桌面运行。[同包单屏结果及证据边界](r35-single-display.md)单独记录这些构建。

[逐包来源、三个环境中的共同检查和各自的实测值](data/r35-same-archive.json)按提交分组。每组在构建机生成 ZIP，随后在另一个全新的托管运行器和本机 Windows 11 上各还原一次。三处都要求 ZIP、清单、63 个文件及网格观察器身份相同。不同提交各有独立的 ZIP。

| 源码 | 托管 Windows Server 2025 | 三处一致的 ZIP SHA-256 |
|---|---|---|
| `b39e215` | [构建](https://github.com/JavaZeroo/termforge/actions/runs/52067831919/job/160995487626) · [还原](https://github.com/JavaZeroo/termforge/actions/runs/52067831919/job/160999867257) | `015916812ccdcee5836c0fd9ac558d09a3980cc4df0b0762a3bfda6fe9f7cc9f` |
| `59174fe` | [构建](https://github.com/JavaZeroo/termforge/actions/runs/52070344681/job/161003496433) · [还原与微软拼音](https://github.com/JavaZeroo/termforge/actions/runs/52070344681/job/161006879997) | `c8fbe0aefed454f0a7aaf9dce7cccdccaeec36a861e373d6146bada397572843` |
| `8418a45` | [构建](https://github.com/JavaZeroo/termforge/actions/runs/52076235855/job/161022182506) · [还原与微软拼音](https://github.com/JavaZeroo/termforge/actions/runs/52076235855/job/161027134694) | `5cf0e5274032e90c438f93add3ddce118d65ca3053c4407c57c09296f9f8f459` |
| `78a49a8` | [构建](https://github.com/JavaZeroo/termforge/actions/runs/52081485782/job/161039073132) · [还原与微软拼音](https://github.com/JavaZeroo/termforge/actions/runs/52081485782/job/161044792135) | `f68dbc5e18a4e632fc01b47a7476f81ab3b1e07e64d27431d4037ee8a8643111` |
| `6c8dc3f` | [构建，另有一项测试失败](https://github.com/JavaZeroo/termforge/actions/runs/52083834220/job/161046591458) · [还原与微软拼音](https://github.com/JavaZeroo/termforge/actions/runs/52083834220/job/161051762949) | `c8ae3efa7262ccdfda90ad699956792ff1d7718f9b930e0b4d20e5e9f750a99f` |
| `5b2a9ae` | [构建](https://github.com/JavaZeroo/termforge/actions/runs/52085647514/job/161052368259) · [还原与微软拼音](https://github.com/JavaZeroo/termforge/actions/runs/52085647514/job/161057562764) | `408f4c1c38c03bd0988f2f09787dbcb39991614e2f2b35e3c660bea25033b9c9` |
| `05845d8` | [构建](https://github.com/JavaZeroo/termforge/actions/runs/52087812577/job/161059265451) · [还原与微软拼音](https://github.com/JavaZeroo/termforge/actions/runs/52087812577/job/161065096768) | `7adb5e1127c6d04666cfee107bc79d548da61219c55d1caad1b184b2aed6e1d4` |

各组的每次运行均检出两个本包 ConPTY 主机和十个来自本包的 DLL。自然退出、关闭窗口的外层 Job 各 5 个进程，三项启动异常各 1 个，显示和应用交叉各 11 个。每次结束时活动进程和强制终止均为零。缺字体时入口退出 1。缺后端或 DLL 变化时，窗口内显示启动失败，关闭后入口退出 0，判断依赖独立读取的提示文字。

Windows 11 26100.9711 为单屏 2560×1440，托管运行器为单屏 1024×768，均为 96 DPI。共用的六个网格检查点使用受控窗口消息。两页从 80×24 缩到 72×21 然后回到 80×24。各点分别核对激活窗口和原生焦点、9×22 像素网格、第 7 列第 4 行的 SGR 事件及页号。第二、三处有墨迹的格子在本机为 32 和 14 像素，托管环境为 29 和 12 像素。此处记录渲染差异，未要求像素完全相等。后台页在重新激活前分别报告 80×24 和 72×21。

两台托管机另用系统键鼠及剪贴板验证历史、粘贴、Vim 和 More。Vim 编辑中实际缩到 60×12，保存文件为 `TF_CANDIDATE_TUI`、粘贴正文及 LF。本机在私有桌面按窗口消息路径得到 17 字节文件，无系统粘贴。More 三个网格为 80×24、78×24 和 60×24，检查四页共 96 行，回到 cmd 得到 750。从 `59174fe` 起，表内各组还原后另在同一包上运行了[默认入口的微软拼音检查](r30-hosted-pinyin.md#工程包默认入口)。`same_observations_as_run` 表示该组再次采集的所有输入法字段与被引组逐项相同。每次仍独立检查归档、文件清单和运行时模块。

自 `78a49a8` 起，表内各组在两台托管运行器的默认入口上还有[查找及部分组合字节粘贴](r30-find-grid.md)。`6c8dc3f` 的同包检查通过，同次构建的 `qt_selective_erase` 在组合标记的第一步失败。[原始日志](https://github.com/JavaZeroo/termforge/actions/runs/52083834220/job/161046591458)和[独立推送构建](https://github.com/JavaZeroo/termforge/actions/runs/52083820374/job/161046539096)都报告 56 项中 1 项失败。失败的程序在 Windows 11 本机仍可复现，条目中的字符完全相同，MSVC 构造的预期为单行数组而实际为行列表。对照程序改为逐行追加，保留全部 77 步与所有字符检查。

`5b2a9ae` 的[独立推送构建](https://github.com/JavaZeroo/termforge/actions/runs/52085615495/job/161052262883)与表内手动构建通过 56 项正式 Qt 检查。Windows 11 还原手动构建中的同一测试程序，查找尺寸、导航、Ctrl+L、普通及选择性擦除五组均通过。恢复后的默认入口和八会话拼音探针仍未命中候选框，见[实际窗口读数](r30-hosted-pinyin.md#观测局限与失败保留)。

`05845d8` 的两台托管机另在解压后的默认入口按 [Ctrl+- 和 Ctrl+=](r30-font-zoom.md#正式构建与解压入口)。放大和缩小字体时，独立控制台与光标、客户区和输入分别核对。观察值在两次解压后逐字段相同，见上表记录的 `hosted_zoom_both_jobs`。托管机实际单屏为 96 DPI。

## 持续输出与标签回收

[解压检查](../../tools/smoke_qt_archive.py)另有 `--session-cycles`。支持单屏 96 或 144 DPI，需要独立的 `--grid-observer` 和同一次构建的 ZIP 身份。该项始终在自有非输入桌面执行。在准备好[同包验证材料](../../third_party/qt/README.md#将同一次构建转到-windows-11-验证)的目录，以实际文件位置和原构建哈希执行下列命令。示例按本机 96 DPI 编写。144 DPI 时使用实测值，参数只检查显示环境，不改变设置。不要在本机加托管输入选项。

```powershell
python -m tools.smoke_qt_archive local/restored `
  --observer "$bin/qt_archive_observer.exe" --grid-observer "$bin/qt_archive_grid.exe" `
  --expected-archive-sha256 $expectedArchive --session-cycles --expected-dpi 96
```

[固定步骤](../../tools/qt_archive_cycles.py)在同一个窗口、同一个首标签里执行 12 轮。原始 cmd 每轮用内置循环输出 2,048 行短 ASCII，核对最后一个编号后进入控制台观察器。第二个标签单独启动 cmd 和相同的程序。先后核对两页的实际文字墨迹、焦点、点击、各自的输入字节、缓冲区、视口和右下角 CPR。点击第二页的关闭按钮后，该页 cmd 和控制台程序须各自返回 91。第一页的控制台程序恢复原模式后返回 0。同一 cmd 及其随包主机须贯穿所有轮次。每轮结束时外层 Job 应有 3 个活动进程，累计进程数为 `3 + 4 × 已完成轮数`。最后由第一 cmd 自然退出 37，入口也应为 37，51 个进程中活动和外层强制终止均须为 0。

首个不符即停。单次观察和进程退出沿用 6 秒，控制台程序自身沿用 60 秒，整组循环另在轮次边界核对 120 秒的期限。每轮末本机保留入口进程的句柄、GDI 和 USER 对象、工作集及专用字节。托管任务只记录正确性与进程回收。该实验核对批次末端和交互，不逐行比对全部历史，不评价长期稳定、资源数值达标或性能等价。

最初用 `5b2a9ae` 的 ZIP 检查时，把后台首次读数当作切回后的预期，第一轮耗尽 48 次请求。随后两次单轮对照观察到第一次查询为 78×24，后续为 80×24。第二次对照在切回前就已两次读到 80×24。主屏有历史时滚动条占用两列，进入备用屏后不再保留该宽度。现允许后台第一次读到这两种尺寸之一，仍要求切回前后都达到 80×24，三处读数分别核对视口和 CPR。[反例](../../tools/test_qt_archive_cycles.py)拒绝滞留的 78 列、无关尺寸、残留进程和外层强制终止。

在 Windows 11 26100.9711 的 2560×1440 单屏上，使用上述观察器复核 `05845d8` 的[同次构建](https://github.com/JavaZeroo/termforge/actions/runs/52087812577/job/161059265451)。ZIP 为 `7adb5e1127c6d04666cfee107bc79d548da61219c55d1caad1b184b2aed6e1d4`。12 轮共 24 次活动标签采样通过。首轮第一次读到 78 列，其余轮第一次均为 80 列。全部 12 轮均在切回前达到 80×24。各轮结束均为 3 个活动进程，最终入口返回 37，Job 累计 51、活动 0、外层强制终止 0。资源原始样本仅留在本机。

### 区分切换中的读数和稳定的网格

用同一份 `05845d8` 工程 ZIP 和独立编译的观察器做[一次 144 DPI 检查](https://github.com/JavaZeroo/termforge/actions/runs/52092689259/job/161074955793)时，第五轮隐藏标签的第一次网格请求没有回复。清理前有 4 个活动进程，清理后为零，退出码 99 来自清理。原事件没有第二次原生读数，成因仍未知。增加记录后做[四组各 12 轮](https://github.com/JavaZeroo/termforge/actions/runs/52093059341)，第一次都已达到 80 列，未覆盖读到 78 列的分支。

另用受控观察器紧靠进入备用屏做首次原生读取。在 96、144 DPI 均观察到缓冲区和视口从 78×24 恢复至 80×24，旧观察器会因两次尺寸不同而退出。把位置查询[安排在恢复之后](https://github.com/JavaZeroo/termforge/actions/runs/52093338683)，光标与 CPR 都为第 24 行第 80 列。先[读完回复再取得第二份尺寸](https://github.com/JavaZeroo/termforge/actions/runs/52093538572)，两者都为第 24 行第 78 列。试验用的等待只放在独立对照程序内。

[网格客户端](../../tools/qt_archive_grid.cpp)会写出两端读数、光标和回复。[驱动](../../tools/qt_archive_cycles.py)仅在该隐藏标签进入备用屏时记录一次 78→80 的过渡。两次视口均须覆盖各自的整个缓冲区，光标必须位于其中一个右下角且 CPR 与其一致。过渡不计入稳定读数，紧接着必须完整核对 80×24。重复变化、已到达 80 列后再缩回、错误回复及普通场景中的变化均失败。

同一旧包的[96 DPI](https://github.com/JavaZeroo/termforge/actions/runs/52093785655/job/161078504359)与[144 DPI](https://github.com/JavaZeroo/termforge/actions/runs/52093785655/job/161078504433)各按两种受控时序运行六轮。每次都观察到预设的过渡和后续稳定读数，每组最终均有 51 个进程、活动和外层强制终止均为零。Windows 11 本机单屏 96 DPI 用另编译的 MinGW-w64 观察器按自然时序跑 12 轮，首轮先读到稳定的 78 列，所有轮次均在切回前后读到 80 列。[同包身份、各观察器哈希和原失败](data/r35-grid-transition.json)只描述上述实验，未把受控时序带入产品。

### 激活标签时先核对原生尺寸

[`f9a02c9` 的单屏 144 DPI](https://github.com/JavaZeroo/termforge/actions/runs/52096369280/job/161098318977)在普通交互、Vim、More 和十二轮回收之后，另启默认入口验证输入法。第一页重新激活时，光标探测前原生视口为 80×24，`CSI 500;500 H` 后读得 `CSI 24;80 R`，第二次原生读取为 72×21，光标也在第 21 行第 72 列。该次检查失败，尚未到拼音输入。它与前述 78 → 80 列的变化不同，不能按同一次转场接受。

[两种顺序的独立控制](https://github.com/JavaZeroo/termforge/actions/runs/52100457522)保持 ZIP 不变，只在合成控制台观察器和驱动间同步重新激活的时点。本机 Windows 11 的 96 DPI、托管 Windows 的 96 与 144 DPI 各取两个新会话。三个环境均得到下表结果。[原始回复、构建身份和回收](data/r35-reactivation-grid.json)

| 已知操作顺序 | 第一次原生读取 | CPR | 第二次原生尺寸与光标 | 再次独立验证 |
|---|---|---|---|---|
| 读完 CPR 后再激活，等新尺寸到位 | 80×24 | `CSI 24;80 R` | 72×21，右下角 | 72×21，右下角 |
| 激活并等新尺寸到位后再发 CUP 和查询 | 80×24 | `CSI 21;72 R` | 72×21，右下角 | 72×21，右下角 |

第一种顺序能产生相同的原生记录。没有记录原失败中每个调用的准确先后。六个控制会话仍核对了稳定网格、光标回复、客户区和下一次鼠标及按键字节。每次该组观察的 Job 共 7 个进程，结束时活动及强制终止均为 0。

[正式检查](../../tools/qt_archive_display.py)在缩小、恢复和两次重新激活时把预期尺寸交给[控制台观察器](../../tools/qt_archive_grid.cpp)。若未达到目标，观察器只回报原生尺寸和视口，不移动光标。仅当读数完整等于上一个已知尺寸时，驱动记录 `pending_native_grids` 并在原期限内再取样。该读数不能通过尺寸检查。达到目标后必须重新核对完整缓冲区和视口、右下角、逐字节 CPR、实际绘制与输入。期间变化、旧 CPR 配新光标、错误尺寸和不完整视口均[按失败处理](../../tools/test_qt_archive_display.py)。没有改变产品缩放、每页 48 条命令上限或时限。

[同一 ZIP 与新观察器的独立验证](https://github.com/JavaZeroo/termforge/actions/runs/52100761661)在两个托管单屏上均先让隐藏页报告上一次的完整尺寸，再激活并核对新尺寸。普通显示、真实交互和微软拼音三个阶段均各记录两次等待，六个稳定检查点依次为 80×24、80×24、72×21、72×21、80×24、80×24。Vim、More、十二轮回收和拼音提交、取消、切换也通过。拼音阶段两页各用了 17 和 37 条观察命令。本机 96 DPI 另做三轮正常激活和两轮隐藏页先读，分别记录 0 和 2 次等待，六个检查点相同。本机没有注入系统输入或改动剪贴板。两组实验均保留原 ZIP 的首次失败，仅用于核验观察器。

### 请求文件发布与控制台输入分开验收

测试驱动先关闭临时文件，再将其重命名为当前标签和步骤的请求名。旧观察器可能已经看到新名字，却无法用 `fopen` 读它。命令还没有执行，等待行记录的驱动最终只能报告没有回复。

* [96 DPI 第一次记录到打开失败的运行](https://github.com/JavaZeroo/termforge/actions/runs/52103142469/job/161108556250)使用 `b60fef4` 的原 ZIP 和带分段记录的独立观察器。第一页第 13 步已完成，第 14 步 `k` 出现了 `request 14`、`open-error 13` 和 `failed 175`。此处还没有为这一步调用 `ReadConsoleW`。同一工作流的 144 DPI 对照通过。该次 96 DPI 日志没有保留 `GetLastError`。
* 两个先前的独立超时分别是[第七页第 2 步 `g`](https://github.com/JavaZeroo/termforge/actions/runs/52101976862/job/161104849462)和[第二页第 22 步 `d`](https://github.com/JavaZeroo/termforge/actions/runs/52102706891/job/161107156924)。前者使用 `f9a02c9` 的 ZIP，后者使用 `b60fef4`。两次都缺少打开请求和读取输入的分段记录，不能推定是哪一环节停顿，也不能算作输入检查通过。
* 在本机 Windows 11 的合成文件对照中，用 `SetFileInformationByHandle` 完成重命名并保持发布句柄打开。新名字已经存在。`fopen` 失败，`errno` 为 13，Windows 错误为 32。只读打开时允许共享读取和删除，可以立即读到完整的 `G 72 21`。释放句柄后两种读法均成功。另一个句柄独占时，两种读法均失败。该控制证明一种可复现的失败机制，无法追溯前述具体运行中持有句柄的进程。

[观察器读取](../../tools/qt_archive_request.hpp)只请求 `GENERIC_READ`，允许持有 `DELETE` 的重命名句柄共存，拒绝共享写入、空文件、过长请求和错误尺寸。打开失败时报告请求编号和 Windows 错误。未延长等待、重发命令或更改产品的输入语义。[原生反例](../../tools/qt_archive_request_test.cpp)固定重命名窗口、独占拒绝、释放后读取和异常输入。

[独立验证](https://github.com/JavaZeroo/termforge/actions/runs/52103927584)固定 `b60fef4` 的工程 ZIP，另编译带分段记录的观察器。96 和 144 DPI 运行器上的原生文件对照都通过。每个运行器用默认入口核对一次两页拼音，再做三次八页拼音。每次八页均核对独立接收端、剪贴板、拼音和进程回收，自有 Job 共 25 个进程，结束时活动和强制终止为 0。本机另用 CMake 和 MinGW 编译原生文件对照，结果一致。原来的三次失败仍按上述证据范围保留。

## Qt 对应源码与替换

[固定源码与校验](../../third_party/qt/README.md#对应源码与动态库替换验证)包含 50,509,856 字节的 qtbase 6.10.3 归档。归档的 `.tag`、版本、提交和 SHA-256 以及 13 个部署组件在 SDK SPDX 里的所属包已核对。SDK 文件的实际字节身份由固定二进制归档、解包文件及产品清单确定。SPDX 中的逐文件 SHA-1 差异保留。

[源码 47a508a 的独立运行](https://github.com/JavaZeroo/termforge/actions/runs/52062545992/job/160978696087)使用 MSVC 14.44.35207、SDK 10.0.26100.0、Ninja 和 Release 动态库。在临时副本替换四个库、九个插件。13 个新 DLL 的 SHA-256 均与 SDK 不同，原程序、字体、CRT 和后端保持不变。原 staging 继续通过校验，修改后的副本会被原清单拒绝。

启动时实见从临时副本加载 Core、Gui、Widgets、qwindows 和 qmodernwindowsstyle。两个标签在 96 DPI 依次验证 80×24、72×21、80×24 及后台重新激活。自然退出和关闭两次外层 Job 共计 7 和 5 个进程，结束时活动数与强制终止数均为零。未观测到加载的其他八个模块没有功能通过结论。[两组 DLL 哈希、配置、网格与回收](data/r35-qt-replacement.json) · [先前构建路径失败](https://github.com/JavaZeroo/termforge/actions/runs/52060566904/job/160972389707)

## 默认入口和应用的联合复核

[固定源码 `3bf8991`](https://github.com/JavaZeroo/termforge/commit/3bf89910d7e9fdb415b75f0291191c4d91d32141) 的 [Windows 构建](https://github.com/JavaZeroo/termforge/actions/runs/52104973848/job/161114511105)、[单屏 96 DPI](https://github.com/JavaZeroo/termforge/actions/runs/52104973848/job/161129526344)、[单屏 144 DPI](https://github.com/JavaZeroo/termforge/actions/runs/52104973848/job/161129526329) 与本机从相同组件还原了同一份 ZIP。文件数 63，SHA-256 为 `6f0944ffd783cbaaab986ee2942c3d719b4b790580adfca375d8b8a70f71f09d`。[逐项身份与结果](data/r35-qt-product-verification.json)列出构建、字体、应用与不同环境的边界。后续证据整理提交没有重标这次构建。

| 核对入口 | 结果与限制 |
| --- | --- |
| 原始 ZIP | 两台新托管机器各保留两页和[八页](r35-eight-receivers.md)两组。后台六页的首键、光标报告和退出分别核对。每台另做 12 轮，每轮输出 2048 行再收回新增页，最终 51 个进程全部退出。Vim 和 More 由测试提供。 |
| 同一构建的独立程序 | 托管构建作业 27 组应用验证分别核对写入、文件和原 cmd 的 750。本机再用原 DLL 测十轮调节字号与十轮缩窗，记录[首键及启动回复交错](r28-application-matrix.md#插入模式首键与调整尺寸后的首键)。本机六组协议测试、另 45 个离屏场景各自使用自有 Job。 |
| Windows 11 本机 | 两台 96 DPI 显示器。`--expected-dpi 96` 和单独 `--eight-tabs` 分别因单屏条件不满足停止。去掉这两个单屏专用参数后，以原工具、原生观察器和固定 Vim 验证两页。在常规路径和带中文空格的测试路径均核对了应用、错误提示与回收。 |
| 本机补充观察 | 仅在 Python 观察器副本的 `qt_archive_cycles.exercise` 和 `qt_archive_peers.exercise` 对实测两屏设独立前置条件。枚举矩形、两台 DPI 及窗口归属均须符合记录。八页和 12 轮回收均通过。产品文件、原生观察器、输入和时限不变。没有移动窗口跨屏，也未据此记本机单屏通过。 |
| 字体与拼音 | 托管离屏平台绘制“汉字终端”时“汉”和“终”缺字，测试输出 `host_fallback_verified=false`。本机离屏四字均有墨迹。两档托管原生窗口及本机 Windows 平台插件另测“汉”“字”“终”，逐字核对字形索引和两格墨迹，均可辨。两页组合时输出移位后，候选窗覆盖 41/232 和 66/473 个墨迹点。96 DPI 的首窗高度为 73 px，先前测得 71 px、10/232。两次左上角相同，不能把早期点数作为固定预期。[实测与试验修正](r30-hosted-pinyin.md#物理候选窗与文字遮挡)单独记录。 |
| 文件和运行库 | 核对 26 个 AMD64 程序和动态库的导入名。常规导入名用 GNU objdump 交叉检查。`OpenConsole.exe` 另有延迟引用 `icu.dll`。静态名称不能证明加载路径。Qt 替换试验只改变临时副本，替换 13 个模块，实际观察到 5 个。 |

本次 Windows 11 的真实拼音、单屏两档 DPI、无开发工具和 VC 运行库预装的干净环境均未核对。历史构建的单屏记录保留各自身份。未测实际物理刷新完成时刻。

## 保留项

* 本机 Windows 11 的非输入桌面和 GitHub 托管 Windows Server 是不同环境。后者预装开发工具。尚无不含 SDK 和已安装 VC 运行库的干净 Windows 11 同包结果。
* 托管 Windows Server 的同包单屏结果和[历史 Windows 11 键帽](r30-native-glyphs.md)、[历史八会话输入法](r155-native-eight-tab-workflow.md)各有独立身份。Windows 11 的本次 144 DPI 和真实输入法未测。跨屏按 [R2 合同](../milestones/R2-local-terminal.md)留给 R4。
* Qt 入口未实现其他 shell 配置、分屏、配置持久化、升级和损坏恢复。Windows 11 的默认入口、字体和候选窗实测只按实际覆盖的场景登记。
* 这些技术检查不作公开分发授权或法律审查。第三方许可、重建及替换材料仍需完成分发前审查。尚无经确认的性能容差，也没有长期稳定性或与原版性能等价的结论。

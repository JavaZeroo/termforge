# WindTerm UI 定向运行时探测

原创探测代码，不是 WindTerm 实现或客户端依赖。结论及限制见[首轮 UI 调查](../../docs/research/windterm-ui-2026-10-23.md)与[字体/主标签调查](../../docs/research/windterm-ui-typography-2026-10-23.md)。只支持报告中固定的官方 Windows x64 / Qt 5 包。

## 自动执行入口

以下由代理执行，无需切换桌面或用户点按。先按[发行包校验流程](../../benchmarks/tools/WINDTERM-LAB.md)准备官方发行物；不要指向日常使用的安装目录。

```powershell
.venv/Scripts/python research/ui/launch.py `
  --source local/windterm-official/WindTerm_2.7.0 `
  --out local/ui-reference/new-run --seconds 120
```

输出目录必须不存在且位于仓库 `local/` 内。程序校验 EXE 和复制子集的完整哈希清单（含 Qt DLL、winpty-agent、插件和资源），创建仅含一个合成本地 cmd 的 profile，将进程以 suspended 状态加入自有 Job 后启动在独立、非输入桌面。它不调用 SwitchDesktop，不复制原用户 profile，不修改原安装。预建 `.wind/profiles/` 避开已定位的首启 OpenSSH/PuTTY 导入路径，并隔离 HOME/USERPROFILE/APPDATA/LOCALAPPDATA；隔离桌面/Job 和环境变量不是网络或文件访问沙箱。默认 widgets 探针只看本地初始状态，typography 探针会打开该合成本地 cmd，均不创建远程连接。

注意：首轮旧启动器的新 profile 曾被 WindTerm 自动填入宿主 OpenSSH 元数据，不能将旧配置称为纯合成状态。本版已修正，静态条件、运行时标志与配置检查见第二轮报告。禁用首启导入后，底部 ShellPane 初始为空，这是与旧样本不同的已声明状态。

启动器打印 PID、主线程 ID、目标及脚本哈希，并生成 `probe.js`。等待目标加载 Qt 后，代理调用 REA `instrument_with_frida`：

```json
{"mode":"attach","pid":12345,"source_kind":"file","path":"<absolute-new-run>/probe.js","duration_ms":3000}
```

PID 和绝对路径必须使用本次启动器的输出，不能枚举/附加日常 WindTerm。Frida 必须由已有 REA provider 提供；启动器不安装工具。探测脚本在指定 GUI 线程的 `DispatchMessageW` 入口读取 `QApplication::allWidgets()`，通过 Qt 导出函数获取父子关系、类名、objectName、可见性和 geometry。随后将唯一 MainWindow resize 到 1360×860，在下一次派发采集第二组。无两组数据、出现 error 或截断都不是成功；短观察窗口可能尚未启动完成，应检查本次进程后有限重试。

导出 REA evidence bundle 到本次 `local/` 子目录；启动器本身不收集 Frida 输出。采集后创建 `<out>/STOP` 文件，或等待最多 300 秒的期限；启动器回收自有进程树，将结果写入 `cleanup.json`，要求 active 为 0。`run.json` 和 `files.json` 分别记录进程身份和复制文件哈希。原始证据、profile、复制资源均留在 ignored local/，不提交。

复制清单共 4,047 项，逐项与固定 ZIP 核验。对 `{相对路径: SHA256}` 使用 Python `json.dumps(sort_keys=True, separators=(",", ":"))` 的 UTF-8 字节计算 SHA-256，结果为 `e459adf2f12adb6a1b7f55e66a9da1c22794185e66e848057d21e0c60d669203`。生成的 profiles.config 和合成会话不属于发行物清单。旧版 4,046 项漏了 winpty-agent，不能启动被调查的本地会话路径。复制子集内 DLL/主题/helper 更改、缺失或多出文件均不能启动；这是内容固定，不是上游签名认证。

## 字体与主标签场景

```powershell
.venv/Scripts/python research/ui/launch.py `
  --source local/windterm-official/WindTerm_2.7.0 `
  --out local/ui-reference/new-typography --probe typography --seconds 90
```

同样使用本次 PID 和 probe.js 调用 REA，观察窗口建议 `duration_ms: 8000`。探针在 GUI 线程采集初始状态，resize 到 1360×860，向唯一合成 SessionTree 叶节点发送 End/Return，采集主标签状态，再 resize 到 2048×1120。采样与 resize 分阶段，过渡期间不归属绘制字体；每条字体观测同时记录实际 MainWindow 尺寸，必须匹配对应快照。四个 snapshot、`scenario_complete`、无 error/截断、运行时 first-run 标志为 0、主标签与 TerminalView 存在且无 MessageBar 是取证门槛。实际 shell 存活还需单独的自有进程观察，不能仅由这些控件推定。

增加 `--scale-factor 1.5` 可做 Qt 环境缩放对照。启动器清除继承的六种 Qt 缩放变量，并仅在参数指定时设置 QT_SCALE_FACTOR；这不修改宿主显示设置。两种状态都保留实际 logical DPI、DPR 和 API 返回的 physical DPI。

QWidget 字体与 QPainter 文本绘制字体分别记录，后者仅读取 device/font，不读文字参数。QString/QFontInfo 临时对象析构；QApplication 返回的最多四个 QList 对象保留至自有进程结束。匹配不到 QWidget 的绘制设备不计入，不声称逐字形 fallback 或所有绘制路径覆盖。

导出 evidence.json 后创建 STOP。退出同时检查 profile 仍只有合成项，结果写入 profile-check.json。随后将指定 evidence 转为可审核的精简结果：

```powershell
.venv/Scripts/python research/ui/summarize.py `
  --run-dir local/ui-reference/new-typography `
  --evidence-id <本次证据ID> --out local/ui-reference/new-typography/summary.json
```

摘要须核对脚本和目标身份、阶段完整性、错误与截断、父链、主区域矩形以及回收和配置。原件保存在 `local/`。审核通过的白名单几何、字体与证据元数据引用到责任 issue 或[证据索引](../../docs/EVIDENCE.md)。

## R1 文字动作参考

已有文字导航与实际菜单证据见 [R1 参考合同](../../docs/research/windterm-r1-text-contract.md)。[r1-reference.yml](../../.github/workflows/r1-reference.yml) 串行运行 `text`、`menu-wrap` 和 `action-context`，各使用两次新合成配置；各自的完成门槛和跨轮比较独立保留。

`action-context` 用于调查查找编辑框的 All/Copy/Paste/Find/Escape 目标，以及多行 PasteDialog 的实际 Return 结果。入口必须使用 `r1_launch.py --scenario action-context --hosted-ci`，仅指定的一次性 hosted 环境允许执行；本机在准备文件前拒绝。`r1_summarize.py --require-context-complete` 要求原始动作、编辑文字、焦点、系统剪贴板、精确 peer 字节及回收齐全。Return 只有在弹窗退出后精确无追加或完整追加一次时才分别记为 cancelled/accepted，不由默认按钮样式推断。

新增探针与纯 schema 测试不构成运行观察；真实结果按保留字段范围独立审核后更新参考合同。`--export-context` 仅在原始 strict 门槛通过后导出安全有序事件，`replay_context` 可重算完整动作门槛；原始运行脚本字节不公开，记录的运行时 source digest 与独立重算的固定模板摘要分开说明。rename、busy 与关闭中的目标行为仍须单独取证，不能从普通查找框结果外推。

## Resize 离线复验

复算历史导出时，按报告核对执行源、导出源与计划 SHA-256。例如[双轴报告](https://github.com/JavaZeroo/termforge/blob/1f8bf759a051f8c5872359ccb5433873666e2dde/research/ui/results/2026-11-04-resize-dual-axis-reference/README.md)分别记录运行源 `dee3c78` 和离线导出源 `2fc3f25`。用对应版本的导出器读取原始目录（`--directory`）和冻结计划（`--plan`），填入报告中的 `--expected-plan-sha256`。`--source-root` 指向对应执行源。使用源码归档时保留其原始 `reference-source.json`。如果参考发行物已移动，用 `--reference-source` 指定其目录。结果写入新 `--destination`，再与报告的公开件 SHA-256 比对。旧公开脚本见[共享模块引入前的快照](https://github.com/JavaZeroo/termforge/tree/2c5d7f0d78475e21b4b52ee988eb4b6de2bc5829/research/ui)。

在已配置的构建目录中，可运行下列离线测试，复验当前脚本的纯高度、测量高度、顺序宽高和双轴场景。

```powershell
ctest --test-dir build -C Release -R '^windterm_resize_(height|height_measured|combined|dual_axis)_(reference|optimized|controller)$' --no-tests=error --output-on-failure
```

## 解释约束

- `rect` 是父控件坐标系下的 Qt QRect `[x1,y1,x2,y2]`，右下端包含在内。尺寸是 `x2-x1+1`、`y2-y1+1`，允许零尺寸；不要把主窗口桌面坐标当成子控件偏移。
- `isVisible()` 为真不代表进入屏幕视口。辅助控件可能在极远坐标；原始树包含这些对象。QSplitterHandle 的命中范围可能比可见分隔线宽。
- widgets 模式有一次明确的窗口 resize；typography 模式另有两次 resize、本地会话打开和更新请求。这些是 controlled replay，不是完全被动观察。
- Qt 5 / MSVC x64 的 QList、QString、虚表位置是特定版本 ABI 假设。非匹配二进制必须拒绝；这不是通用 Qt SDK。
- 名称只读 objectName，不读窗口标题、编辑器内容或会话文本。仍只允许全新自有配置。
- 两次 QList 返回值的存储保留到本次进程终止；QString 临时对象显式析构。探测会扰动进程，不能拿它测性能。
- typography 模式测得的是 Qt DPI/字体返回值与部分绘制调用。实际物理像素、延迟、逐字形 fallback、真实跨屏 DPI、悬停/拖放/持久化仍需要额外场景。

验证准备守卫（不执行目标）：

```powershell
.venv/Scripts/python -m unittest research.tests.test_ui_probe research.tests.test_ui_typography -v
```

## 本地 Shell 与回环 Telnet 的剪贴板快捷键

`r1-reference.yml` 在一次性 GitHub hosted Windows 上复制冻结的启动器，分别使用 `local/r2_drivers` 的 `action-context` 入口和 `local/r2_shell_drivers` 的 `text` 入口。`r30_key_context.js` 共用按键顺序，每轮都使用独立 Job、空配置和唯一的合成会话。Telnet 记录回环接收字节。本地 Shell 经 `r1_fixture.py` 记录 `msvcrt.getwch()` 读到的字符，另行转成 UTF-8 便于核对。焦点须留在终端。先写入三个单行样本，分别发 Ctrl+V、Shift+Insert 和 Ctrl+Shift+V。再对同一条含汉字和组合重音的合成行调用 `selectLine()`，把剪贴板重置为对照值，分别发 Ctrl+Insert、Shift+Delete 和 Ctrl+Shift+C。每轮读回剪贴板并向独立 peer 发送 `|` 分隔符。这里发的是 Qt 5 键盘事件，未覆盖物理键盘布局。

`r30_key_context.py <运行目录1> <运行目录2> --out <摘要>` 核对两次回环观测的来源、进程、探针、输入、顺序、完整性、对照和回收。另加 `--shell` 核对两次本地 Shell 观测。两类驱动、模板指纹和合成文本独立校验。仅导出相同的合成文本和限定字节。原始观测留在 runner。本机可用 `python -m unittest research.ui.test_r30_key_context` 核对拒绝路径，无需接触系统剪贴板。

# ADR-0007：Windows 正式采用随包固定微软 ConPTY

- 状态：已确认路线；整合与验收未完成
- 日期：2026-10-28
- 决策者：项目负责人（用户）
- 确认依据：在比较系统 ConPTY、随包固定微软 ConPTY 和 WindTerm 2.7.0 使用的 WinPTY 后，用户明确“现在明确 随包固定微软 ConPTY”。

Windows 11 x64 产品的本地 Shell 后端采用随应用分发、版本和来源固定的 Microsoft ConPTY。集中整合和优化这一条产品路线；系统自带 ConPTY 和 WinPTY 可保留为诊断对照，不继续作为并行产品路线扩展。该次决定只选择 PTY 后端；后续自主 C++ 核心与当前 Qt Widgets GUI 的确认见 [ADR-0008](0008-cpp-core-qt-widgets.md)。路线确认不宣布现有实验实现已经可交付。

## 依据与取舍

随包版本可固定行为和升级节奏，已有加载、API 生命周期、包身份及错误处理实现可复用。[固定后端对照](../research/conpty-margin-backends.md)证明它在指定输入下保留了系统版本丢失的滚动区域命令；代价是承担组件分发、升级及兼容回归。这是限定正确性依据，不是性能排名或 WindTerm 等价证明。

WindTerm 2.7.0 官方说明为避免 vi 的非法字符而改用 WinPTY，[已有本地 cmd 观察](../research/windterm-ui-typography-2026-10-23.md)也实际启动了 winpty-agent。用户在知悉该事实后选择不同的内部后端；[ADR-0006](0006-confirmed-project-direction.md)确认的原版行为优先、重要差异确认和性能容差约定继续生效。

## 实施与确认边界

- 复用 [#47](https://github.com/JavaZeroo/termforge/issues/47) / [Draft PR #50](https://github.com/JavaZeroo/termforge/pull/50) 已有固定包接入及限定修复，不另起一套后端。现有 `Microsoft.Windows.Console.ConPTY 1.25.260930003` 可作整合起点；具体版本、宽度 flags 和内部实现没有被本次用户确认永久锁定。
- 保持同包 `conpty.dll` / `OpenConsole.exe`、来源与许可、构建/运行身份检查及完整生命周期；组件缺失或身份错误明确失败，不静默切回另一条产品路径。后续升级固定来源并复验实际行为。
- 合并及切换产品默认前，验证声明配置的完整 shell/TUI、resize/历史、输入、工作区与回收合同；保留内部跳过、旧失败和环境缺口。正式路线与代码是否合入、是否通过验收分别记录。
- 后端选择不自动批准与原版不同的滚动区域或原生控制台行为。#34 / #41 / #56 中的具体原版差异继续留证；按原版优先调查，接受重要差异或修正原版缺陷前取得用户确认。
- 正式终端核心和当前 GUI 路线已由后续 [ADR-0008](0008-cpp-core-qt-widgets.md)确认；具体实现、原版差异与整体验收继续分开。性能数值容差在可靠基线后另行商定。

## #29 的固定源码修订

2026-11-25 用户确认基于同一个固定 Microsoft Terminal 源码提交验证 ConPTY 修订版，保留原样 `--resize` 并通过真实 Win32 兼容性检查。修订版继续使用同一微软源码和原 API 家族，增加有序重排报告。Qt 产品构建会校验源修订身份、同构建的 DLL/EXE、MIT 许可及上游 NOTICE。官方包保留作对照。 [用户决定与验收](../research/r29-bcd-local-addressing-decision.md) · [源码与复建](../../third_party/conpty/README.md)

## #28 焦点模式查询的内部接口决定（2026-12-02）

用户确认 #28 采用新的 ConPTY／宿主接口，并要求「避免workaround和为了适配旧版本的代码」。应用请求 `CSI ?1004$p` 时，由持有应用焦点模式的 ConPTY 读取当时的状态，Qt 在处理该条输出的位置将回复加入已有输入队列。默认、开启、关闭的回复状态依次为 2、1、2。与 DSR、CPR 混排时，子进程应按发出请求的先后顺序收到回复。

正式固定源码构建要求匹配的接口、DLL 与宿主；缺失或身份不符时明确失败。上游的焦点订阅和原生 Win32 焦点事件仍按其各自语义工作。直接从 ConPTY 回写子进程会打乱混合查询顺序，而从宿主订阅序列推算应用状态在复位后会取错值。[同输入反例](https://github.com/JavaZeroo/termforge/actions/runs/46835283312/job/143302076614) · [有序接口原型与五组对照](https://github.com/JavaZeroo/termforge/actions/runs/46840456304/job/143319439669) · [正式验收 #28](https://github.com/JavaZeroo/termforge/issues/28)

## #28 应用 DA1 与启动握手（2026-12-26）

针对[有序事件方案和公有属性列表](../research/r28-da1-startup-handshake.md)，用户在本次 R2 会话答复「目标是这样的，有限以windterm为准，除非windterm有bug，那可以倾向于修复。」据此采用固定原版的应用 DA1 字节。该列表用于兼容，不能据此声称每个扩展都可用。固定原版在两个会话中分别对无参数、零参数、重复、DECID 和混合查询给出了相同的回复。[逐条往返记录](../../research/ui/fixtures/2026-12-26-primary-device-attributes.json)

正式入口要求 `ConptyCreatePseudoConsoleWithOrderedQueries`。保持启动探测静默，只有应用发起的查询才伴随本会话的有序记录。Qt 在记录位置将回复放进已有输入队列。原生输入端不截获这条应用回复。上游普通创建入口和继承光标所需的握手仍保留。严格离线回放的 VT102 响应是另一项合同。原版非零及多参数请求另按[实际拼写、正文和光标](../research/r28-da1-startup-handshake.md#非规范参数的原文与光标)有界处理。

## 备用屏尺寸读取和传统鼠标输入（2026-12-27）

在有序会话中，成功的原生备用屏映射已经给出正确光标。若 VT 窗口输入仍有效且位置未变，固定后端可以用这个位置完成查询，仍将光标请求发给宿主。匹配的迟到 CPR 只清除待确认状态，不覆盖应用随后移动的光标。#28 的并发读取另按 [ADR-0009 决策 16](0009-r2-scope-decisions.md) 限定。常规读取、非映射路径及非目标输入模式不使用这一确认。

传统鼠标的应用协议是六个字节，其中高位坐标不具有独立的 UTF-8 文本含义。Qt 在固定输入管道中传递后三个字节的十进制值，由后端只为活动 VT 读取恢复坐标原值。原生记录接口不暴露内部标记。该内部格式不作为面向应用的新增扩展。[高位坐标与三种读回](../research/r28-mouse-reporting.md)

## 已知差异

按 #41 的裁决，以下差异**书面接受**，作为 R2 的声明边界而非待修缺陷。

- **主／备用屏 margin 的原生可见性**：随包固定 Microsoft ConPTY 在源控制台保留 `2;3r` / `4;5r`，末端恢复 `REGION_C` / `REGION_D` / `BOTTOM_FIXED`；但源控制台 CHAR_INFO 的 margin 仍与系统后端同为不匹配。系统后端的对照、VT-off 反例、旧 passthrough flag 的拒绝及第一方来源见[每屏 margin 的同源 A/B](../research/conpty-margin-backends.md)。
- **边界**：依赖原生 Console API 读取屏幕状态的应用，可能与末端呈现不同步。该差异不阻塞 #27／#28 在 VT／transport／末端层的验收；原生层的证据缺口单独保留，不用末端通过替代。
- **重启条件**：若后续需要原生 API 精确同步（例如依赖 `CONSOLE_SCREEN_BUFFER_INFO` 的应用），由 [#56](https://github.com/JavaZeroo/termforge/issues/56) 重新评估上游修复或可维护 MIT fork，并按 [ADR-0006](0006-confirmed-project-direction.md) 的原版优先原则重新取得用户确认。

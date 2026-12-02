# 固定 ConPTY 焦点模式查询原型

本提案影响 Windows 本地终端中应用发出的 `CSI ?1004$p`。WindTerm 2.7.0 在默认、开启和关闭焦点模式后分别回复 `CSI ?1004;2$y`、`CSI ?1004;1$y`、`CSI ?1004;2$y`。启用模式后切到外部进程窗口再切回来，对端仍只收到分隔键。两种操作各有独立观测。[原版样本](../../research/ui/fixtures/2026-12-02-focus.json) · [前台窗口切换](https://github.com/JavaZeroo/termforge/actions/runs/46828606052/job/143279785403)

在两次独立的原版会话中，额外两组输入将 `DSR 5n` 放在焦点查询之前或两个焦点查询之间。两个回复方的字节顺序和应用发出请求的顺序一致。每组以已知坐标的 CPR 结束。固定源码 `dc8ae365847d41f62d1ebca93815bb00959bc12f` 的既有 R2 修订仍传递状态回复与 CPR，焦点查询无回复。[原版五阶段字节](../../research/ui/fixtures/2026-12-02-focus.json) · [既有固定 pair 对照](https://github.com/JavaZeroo/termforge/actions/runs/46834833932/job/143300602927)

微软代码在 `AdaptDispatch::RequestMode` 中读取应用实际设置的 `TerminalInput::Mode::FocusEvent`。ConPTY 为接收 Win32 焦点事件另行请求宿主保持 `?1004h`，并在应用复位后重新发出该请求。在该层直接写控制台输入可以答对三个独立查询，却把两个交错样本中的焦点回复提前到 Qt 的设备状态回复之前。[同源码直接回复负例](https://github.com/JavaZeroo/termforge/actions/runs/46835283312/job/143302076614)

## 可选择的宿主约定

1. 保留既有入口和行为，在 #28 继续登记缺失的查询回复。
2. 采用此分支的显式创建入口 `ConptyCreatePseudoConsoleWithOrderedFocusQueries`。应用查询发生时由 ConPTY 读取模式，把值交给宿主按输出流顺序加入既有回复队列。对应用保持公有 DECRPM 格式。既有 DLL 创建入口继续传递原始请求。

原型在查询的最后一个字节处发送 CAN 结束可能已分段传出的前缀，再发带实测模式的内部 `CSI ?1004;Ps$p`。只有选择新入口的宿主启用这个解码。应用自行送入相同的多参数拼法时，ConPTY 会先消耗它，应用不能借此指定回传状态。这份约定只包含 1 和 2 两种结果。既有的启动焦点订阅、复位后重新订阅以及主机输入事件的 Win32 转换路径均继续使用。

同一修订 pair 已用新旧两个入口对照。旧入口复现原基线，新入口的五组子进程字节和传输实写均符合原版顺序。另验了在两次独立输出调用之间拆开查询、应用自行输出内部拼法、真实窗口切换及显式 Win32 焦点事件。宿主加载到没有新入口的固定 DLL 时会使用原入口，继续原先的输入与查询行为。[新旧入口和控制样本](https://github.com/JavaZeroo/termforge/actions/runs/46840456304/job/143319439669) · [缺少新入口的同宿主对照](https://github.com/JavaZeroo/termforge/actions/runs/46841593537/job/143323327528)

此分支供决定宿主约定。固定格 Vim 验证和原 MSYS DLL 的 resize 验收分别跟踪。

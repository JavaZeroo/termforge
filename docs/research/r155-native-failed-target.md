# 真实启动失败标签上的微软拼音与会话隔离

在 Windows 11 x64 build 26300 的 96 DPI 主屏上，WindTerm 2.7.0 和正式 Qt 6.10.3 的标签各尝试启动一个确实不存在的可执行文件。两端都显示启动错误，仍可在失败标签中打开系统微软拼音候选窗。按空格或 Esc 后，旁边存活的接收器保持空文件。切回存活标签并重新组词，才向该标签的真实子进程交付一次「你好」。[两侧逐阶段观测、各接收文件和构建身份](data/r155-native-failed-target.json)

| 操作 | WindTerm 2.7.0 | TermForge Qt |
|---|---|---|
| 打开失败标签 | 活动 TabBar 指向 B。错误文本包含 `WinPty Error: start terminal process -> CreateProcess failed`，随后显示「会话已断开连接，按回车重新连接。」 | D 的标签标明启动失败，模型记录 `CreateProcess: 2`、PID 0，七个独立接收器运行。真实状态行裁片有 397 个错误色像素，正常 A 的同一区域为 0。 |
| 失败标签输入 NIHAO 并按空格 | 组词时命中系统候选窗，空格后消失。B 没有启动接收器，A 文件保持空。 | 事件先报告 D 的预编辑 `ni'hao`，再送到 D 一次「你好」提交。七个存活接收器的文件全空，错误行像素逐字节保持。 |
| 失败标签重新组词并按 Esc | 候选消失，A 仍为空，失败标签保留断开提示。 | 收到空的输入法事件，候选消失，存活接收器均为空。另一次组合中切回 A，失焦回调提交的 `ni'hao` 仍属于 D，A 仍为空。 |
| 返回正常 A 并按空格 | 原接收文件只有 UTF-16LE `60 4f 7d 59`。 | A 文件只有 UTF-8 `e4 bd a0 e5 a5 bd`。再关闭失败的 D 后，A 的 Ctrl+C 只追加 `03`，其余六个已启动的后台接收器最终仍为空。 |

Qt 在新建目录选择 `missing-receiver.exe` 进入真实 CreateProcess 失败路径。采样时逐目标区分“文件不存在”和“已启动且文件为空”。结束后再次独立读取七个接收文件、失败目标的空目录、原版 A 的 UTF-16LE 文件与原版 B 的文件缺席。Qt 七个实际子进程均自然退出 0，失败目标没有子进程退出码，八个内层 Job 全部回收。原版在有界关闭后由其 Job 回收，根退出 124，外层自然退出 0。[固定构建](https://github.com/JavaZeroo/termforge/actions/runs/46868145692/job/143414883366) · [原生观察入口](../../src/qt/ime_native_tabs_test.cpp)

原版首次采样中，TabItem 没有提供 SelectionItemPattern，控制器在失败标签暂停送键。第二次以原生 TabBar 的活动标签名、同页可见错误文本、进程拥有的前台与 Scintilla 焦点共同识别 B，再执行物理输入。Qt 逐点核对聚焦 GUI 线程的微软拼音标识与原生模式，剪贴板和系统布局均未参与本轮操作。[首次观察与第二次实际送键](data/r155-native-failed-target.json)

## “关闭／错误”的证据范围

#155 创建时将“隐藏／切换／关闭／自然退出／失败目标”并列，随后正文将这组场景简称为“关闭／错误”。实际启动失败由本次两端复现。组合期间由子进程自行返回 23，已有独立 Win32 句柄、候选和切换记录。用户直接关标签或窗口时，已按用户确认的取消语义核对未确认文字零额外交付、先前明确提交保留。运行中 ConPTY 读写中断属于另一种故障，本次没有触发。在 #155 和 R2 文字交互合同中均未找到必须强制中断一个运行中的 ConPTY 的条款。R2 的最终包仍按可靠性合同单独核对声明配置的错误、退出与 Job 回收。[#155 按原条目逐项审查](https://github.com/JavaZeroo/termforge/issues/155#issuecomment-6514769491) · [退出 23 和关闭对照](r155-original-switch-close.md) · [关闭时序](r155-close-commit-boundary.md) · [R2 出口合同](../milestones/R2-local-terminal.md)

#155 当前两条剩余验收已有固定微软拼音的错误目标、焦点及接收隔离记录，也有真实单屏 96/144 DPI 的 glyph 与交互关联。早期计划还讨论过 256 个 UTF-16 单元、非法代理项、属性及替换范围、NUL 与重复提交等通用公开事件边界。这些项目与固定拼音成功交付的证据范围不同，历史候选 #165 和 96/144 DPI 的成功均不能证明它们在当前源码全部通过。[改写为限定验收的讨论](https://github.com/JavaZeroo/termforge/issues/155#issuecomment-6538678912) · [历史候选及其边界](https://github.com/JavaZeroo/termforge/pull/165) · [单屏 96 DPI 菜单](r155-qt-menu-zoom.md) · [单屏 144 DPI 八会话](r155-single-144-native.md)

# 固定微软拼音、系统剪贴板与八个正式 Qt 标签

Windows 11 build 26300 的 96 DPI 主屏上，八个正式 Qt SessionPage 同时运行八个固定 ConPTY 子进程。A 通过真实双击和 Ctrl+Shift+C 复制 🙂，B 经 Ctrl+Shift+V 粘贴，随后在真实微软拼音候选窗可见时处理输出及窗口缩放，按一次空格提交「你好」。B 最终只收到 `f0 9f 99 82 e4 bd a0 e5 a5 bd`，其它七个子进程均未收到这段输入。[固定源码构建](https://github.com/JavaZeroo/termforge/actions/runs/46853311315/job/143363335572) · [22 个采集点的字节、焦点、事件与候选窗](data/r155-native-eight-tab-workflow.json)

| 目标和操作 | Qt 与系统可见状态 | 独立子进程终态 |
|---|---|---|
| A 输入 NIHAO 后点击 B，随后返回 A 再组合、Esc 和 Ctrl+C | A 隐藏时收到一个拉丁文本提交 `ni'hao`。返回后的 Esc 清理第二次组合，文件不增加。Ctrl+C 再增加 `03` | `6e 69 27 68 61 6f 03`，自然退出 0 |
| B 粘贴，组合期间受控输出 120 行、原生 resize，按一次空格 | 组合前后只出现 B 的预编辑事件。输出和调整时无提交，模型网格从 88×21 变为 98×23，末行 `seq=120` 可见。系统候选矩形在采集点均为 [102,171,763,243)，空格后消失 | 🙂你好，共 10 字节，自然退出 0 |
| C 组合时点击自身关闭按钮 | Qt 向即将关闭的 C 发送一次拉丁文本提交，焦点随后转给 D | 空，取消退出 91 |
| D 组合期间子进程自行返回 23 | 采集时 D 已 EOF、Job 归零，标签仍有焦点，系统候选窗仍在。再切换 A 时 Qt 向 D 发送拉丁文本提交，候选消失 | 空，自然退出 23 |
| E–H 始终处于后台 | 每次采集均为空 | 四个空文件，均自然退出 0 |

A、C、D 的拉丁文本是输入法发送的非空 `QInputMethodEvent::commitString`。A 的实时独立文件证明文字确实送达原目标。C 和 D 只有控件收到事件，独立文件保持为空。显式 Esc 则出现两个空的 Qt 输入法事件，实际零字节。原版同样会把拉丁文字送达仍在运行的旧标签；直接关闭时原版接收器实际收到五个拉丁码元。详见[原版切换、关闭和退出句柄对照](r155-original-switch-close.md)。D 覆盖的是非零子进程退出；后端读写错误属于另一条路径。[逐目标事件与文件](data/r155-native-eight-tab-workflow.json)

物理双击命中合成行 `TF08|🙂|Z` 的表情，系统剪贴板起始为空。复制后核对拥有者为本轮 Qt 进程，`CF_UNICODETEXT` 是 `d83d de42 0000`，包含终止码元。结束前重新核对拥有者、序号与内容，再恢复空剪贴板。每个目标通过自己输出的 PID 和 nonce 定位独立接收文件；ReadConsoleW 客户端实时写入并刷新 UTF-8。八个内层 Job 均 EOF、清理通过、活动进程归零，观察器自然退出 0。[输入与清理记录](data/r155-native-eight-tab-workflow.json)

测试使用专用 Windows QPA 入口 `qt_native_ime_tabs_test --native-ime-tabs <新目录>`，先校验隔离租约、自有 Job 与 stdin 的 GO 握手。外部控制器读取公开 tab、关闭按钮及表情的屏幕坐标，逐次校验物理点击所有者；按键均经 SendInput。Qt 事件过滤器只读记录每个被观察控件；控制文件只触发合成子进程输出、EOF 与取样。每次取样核对前台、Qt 焦点及固定微软拼音，并对主屏以 24×16 物理像素步距采样 TextInputHost 的 CoreWindow。首次延后观察时仍在输出，第 120 行在 resize 后的观察中确认，不能据此拆分两种操作的独立影响。[观察入口](../../src/qt/ime_native_tabs_test.cpp) · [独立接收器](../../experiments/shell/eight_session_client.cpp)

原始构建因测试用字节参数的重载歧义失败。修订后的首个驱动遇到 PowerShell 同名命令，在第一个工作流输入前结束，八个子进程已回收；改为唯一函数名后，同一完整构建完成本轮。运行清单、两份驱动身份、初次失败和最终运行均已留证。独立 144 DPI、后端传输错误与完整通用输入合同仍分别核对。[构建与限制](data/r155-native-eight-tab-workflow.json)

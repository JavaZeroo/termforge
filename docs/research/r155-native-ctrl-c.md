# 固定微软拼音组合期间的 Ctrl+C

同一台隔离 Windows 11 VM 的同一会话中，分别在未组合、拼音 `ni'hao` 组合中、提交「你好」后输入 Ctrl+C。每次使用 SendInput 发送 Ctrl 按下、C 按下、C 松开、Ctrl 松开，核对前台窗口、焦点、GUI 线程、固定输入法 profile 与四条事件的提交数量。程序自身只观察消息。运行包基于 `bc3b0ea` 的 Qt Widgets、终端输入及源码修订版 ConPTY；编译源为 `a0331d4`。运行前逐文件核对 30 个运行时 DLL、EXE 和字体哈希。[构建](https://github.com/JavaZeroo/termforge/actions/runs/46653921139/job/142665134929) · [实际记录](data/r155-ctrl-c-pinyin.json)

| 时点 | 自有窗口的原生 C 按下消息 | 终端控件的 Qt 事件 | 子进程收到的字节 |
|---|---|---|---|
| 输入拼音前 | WM_KEYDOWN，VK_C，Ctrl 按下 | ShortcutOverride、KeyPress、KeyRelease，均为自发 Ctrl+C | `03` |
| 固定拼音正在组合 | WM_KEYDOWN，VK_PROCESSKEY，Ctrl 按下。ImmGetVirtualKey 还原出 VK_C | 该时段三个阶段均为零条 Ctrl+C 事件 | 空 |
| 提交「你好」后 | WM_KEYDOWN，VK_C，Ctrl 按下 | 同第一阶段 | `03` |

原生过滤器在 C 键对应的扫描码上记录消息，始终将消息交回 Qt。WM_KEYDOWN 的 VK_PROCESSKEY 与还原出的 C 证明输入法处理了此次 C 按下。组合时仍可观察到普通 C 松开消息。没有观测输入法内部具体的回调或返回值。[微软关于 ImmGetVirtualKey 的语义](https://learn.microsoft.com/en-us/windows/win32/api/imm/nf-imm-immgetvirtualkey)

组合中输入 Ctrl+C 后，延后观察点仍为原来的 preedit，期间没有 commit 或 cancel。随后单独按 Esc 取消，重新组合并以空格提交。独立 ReadConsoleW 接收文件为 `03 e4 bd a0 e5 a5 bd 03`，首尾两个控制字节和中间唯一一次 UTF-8 提交均与动作位置一致。子进程自然退出 0，读到 EOF。观察器及内外监督 Job 的回收均已核实。本次在 Windows 11 x64 build 26300、Qt 6.10.3、DPR 1 的单会话完成一轮。[观测代码](../../src/qt/ime_native_single_test.cpp) · [字节和 Job 记录](data/r155-ctrl-c-pinyin.json)

WindTerm 2.7.0 已有固定拼音组合中 Ctrl+C 后 ping 持续输出的外部观察。原版内部按键路由与对端字节仍缺同层证据。[原版观察](https://github.com/JavaZeroo/termforge/issues/155#issuecomment-6509507001)

## 候选面板的既有证据

2026-11-24 在同一项目的隔离 VM，冻结的 Qt 分支已独立核对固定拼音、组合期间调整窗口尺寸、取消及单次提交 6 B。退出顺序修正后，退出码为 0、内外 Job 回收完成。图像及 UIA、TSF、IMM 的后续检查仍缺候选列表与焦点文档的直接关联。TSF 的 UI 元素枚举为空，IMM 记录了输入上下文请求的 CFS_EXCLUDE 矩形。该矩形无法证明屏幕上的候选窗实际边界。[旧源码与四份观测](https://github.com/JavaZeroo/termforge/blob/cb3c15e/research/ui/results/2026-11-24-qt-ime-single/README.md)

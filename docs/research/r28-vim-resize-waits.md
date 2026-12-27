# 原版 Vim 的编辑中缩放与竞争读取

固定输入为 Vim 9.1 在插入模式显示 `TF_CANDIDATE_`，由宿主从 80×24 缩到 60×12。只有收到 VimResized 写出的目标尺寸并看到新网格完成重绘，才发送一次 TUI。缩放时对端报告了光标位置，也不能推断 Vim 已完成窗口事件处理。[独立验收入口](tui-vim-trajectory-2026-11-02.md#编辑中缩放的独立用例) · [环境及逐组记录](data/r28-vim-resize-observations.json)

## 本机独立对照

Windows 11 x64 10.0.26100.9711，使用官方未修订 Microsoft.Windows.Console.ConPTY 1.25.260930003，独立 C++ 宿主和固定原版 MSYS。两批分别在第四次和第十四次停止，共 18 次。15 次保存了完整的 `TF_CANDIDATE_TUI` 和 LF，返回原 cmd 并算出 750。另三次在发键前超过该独立宿主的 6 秒期限。宿主已写出 `CSI 1;14R`，第 12 行是 `~`，没有写出 VimResized 文件。18 个 Job 最终活动进程均为零。此配置未使用 Qt。

仅在发生超时后，对本次 Job 内路径与夹具一致的 Vim 使用 Windows 进程快照和 DbgHelp 读取线程调用栈。每次相隔 250 ms 取样两次。按固定 DLL 的镜像基址加返回偏移量减一，使用 DLL 自带符号离线核对调用点。六次结果均包含下列三条调用路径。本机另有 Windhawk 线程，无依据将故障归于它。

| 线程 | 超时时的调用路径 |
| --- | --- |
| `conssel` | [thread_console 和 peek_console](https://github.com/git-for-windows/msys2-runtime/blob/2e2ef940151485490aff0c7b00c00965ef7a71a4/winsup/cygwin/select.cc#L1149-L1186) → [process_input_message 清理输入](https://github.com/git-for-windows/msys2-runtime/blob/2e2ef940151485490aff0c7b00c00965ef7a71a4/winsup/cygwin/fhandler/console.cc#L1517-L1531) → ReadConsoleInputW |
| `vim` | select_stuff::cleanup → [console_cleanup](https://github.com/git-for-windows/msys2-runtime/blob/2e2ef940151485490aff0c7b00c00965ef7a71a4/winsup/cygwin/select.cc#L1226-L1239) → [cygthread::detach](https://github.com/git-for-windows/msys2-runtime/blob/2e2ef940151485490aff0c7b00c00965ef7a71a4/winsup/cygwin/cygthread.cc#L348-L352) → WaitForSingleObjectEx |
| `consm` | [cons_master_thread 等待输入互斥锁](https://github.com/git-for-windows/msys2-runtime/blob/2e2ef940151485490aff0c7b00c00965ef7a71a4/winsup/cygwin/fhandler/console.cc#L356-L373) → WaitForSingleObjectEx |

## 两种通知方式的独立对照

[诊断版本 `a1f712b`](https://github.com/JavaZeroo/termforge/commit/a1f712b34fea02ac7d4711607008d4b72445ed8f) 在固定微软源码上记录带映射的缩放、原生窗口事件入队、Peek、Read 和活动网格查询。只记录尺寸、事件类型及记录数量。每一轮用新的 Vim、原 DLL 和独立 Job。两组交替先后次序，均执行相同的两步网格调整，一组正常通知两次，另一组在控制台锁释放前只发一次最终尺寸。后者仅供诊断。此构建包含额外记录代码，可能影响线程调度。

[第一批](https://github.com/JavaZeroo/termforge/actions/runs/48920623172)两组各 12 次均完成了完整编辑、保存和退出。逐步通知的 12 次都记录到 60×24、60×12。仅发一次的 12 次都只记录到 60×12。两组外部尺寸查询均已读到最终网格。首批未复现故障，不能据此选择合并方案。

[第二批](https://github.com/JavaZeroo/termforge/actions/runs/48921454042/job/150461421209)使用相同诊断源码，按相同步骤重新构建。逐步通知组第 2、4、10 轮，最终通知组第 9、10 轮均停在发键前。其余 19 次完成了整个流程。五次失败都没有读到 VimResized 的目标值，末行仍是 `~`。所有监督 Job 均回收。下表只列从本轮开始缩放到读入普通按键之前的记录。括号里的数值是调用请求的记录数上限。

| 阶段 | 逐步通知的 3 次失败 | 只通知最终尺寸的 2 次失败 |
| --- | --- | --- |
| 原生尺寸事件入队 | 60×24、60×12 | 60×12 |
| Peek(2048) | 两条都可见 | 一条可见 |
| 查询活动网格 | 60×12 | 60×12 |
| Read(2176) | 已取走两条 | 已取走一条 |
| 再次查询活动网格 | 两次均为 60×12 | 一次为 60×12 |
| Read(1) | 队列已空，等待新记录 | 队列已空，等待新记录 |

成功对照中也能见到 Read(2176)。例如第一批只发最终尺寸的第 2 轮，直接读走了尺寸事件，没有先前的 Peek(2048)，之后正常收到 TUI。原生记录可以区分输入队列的读取顺序，但不含调用方的线程标识。固定 MSYS 的 [INREC_SIZE 是 2048](https://github.com/git-for-windows/msys2-runtime/blob/2e2ef940151485490aff0c7b00c00965ef7a71a4/winsup/cygwin/local_includes/fhandler.h#L38)，[控制台主线程的初始容量还增加了 128](https://github.com/git-for-windows/msys2-runtime/blob/2e2ef940151485490aff0c7b00c00965ef7a71a4/winsup/cygwin/fhandler/console.cc#L284-L305)。这与实测请求数量相符。

合并通知没有消除这条失败路径。两批不用于比较失败概率，额外的事件记录和合并实验均未放入正式产品。

## 托管 Qt 的线程等待

[诊断版本 `c8cbece`](https://github.com/JavaZeroo/termforge/commit/c8cbece431431be9fccbf98836c121ccce5af84a)使用正式 `termforge.9` 补丁和固定 Vim、原始四个 DLL 及终端描述。相对 `d420d56`，只有诊断工作流和测试入口有差别。Qt 的缩放检查已失败后，才从监督 Job 找到本次临时目录中的 Vim，在两次只读线程快照中提取指定线程的系统调用名和 MSYS 返回偏移。此版本不含上面的原生队列记录器。

[首轮](https://github.com/JavaZeroo/termforge/actions/runs/48921258379/job/150460756152)十次完成。[另一次构建](https://github.com/JavaZeroo/termforge/actions/runs/48922043230/job/150463367168)第 2、8、9、10 次超时，其余六次完成。四次失败时 Qt 传输已提交 60×12，映射后的查询和第 1 行第 14 列回复已完成。尚未发送 TUI，VimResized 文件不存在，最后一行仍为 `~`。每次超时的两份调用栈都与前述本机的三条调用路径匹配，包括 MSYS 的七个返回偏移。二十个 Job 的活动进程均已归零。

## 原 DLL 正式复测

两批都使用正式 Qt 离屏环境、`termforge.9` 和原 DLL。两次构建的测试代码相同，第二次仅调整工作流中独立检查的执行条件。两批均未加入事件记录器或线程采样。每轮使用新 Job，限定一次输入，十轮中任一失败都会令整组失败。

| 构建与运行 | 完成编辑、写盘、退出并恢复主屏 | 发键前重绘未完成的轮次 |
| --- | --- | --- |
| [`d420d56`](https://github.com/JavaZeroo/termforge/actions/runs/48922002100/job/150463236222) | 8/10 | 6、9 |
| [`e7e829d`](https://github.com/JavaZeroo/termforge/actions/runs/48922175046/job/150463799803) | 7/10 | 1、5、9 |

五次失败时，Qt 已提交 60×12 并回复 `CSI 1;14R`，末行仍为 `~`，未生成 VimResized 文件，尚未发送 TUI。不能把这五次计作首键丢失。通过的十五次均核对了实际 TUI、返回主屏后的 `CSI 4;10R`、精确的 17 字节文件和原 cmd 的计算结果 750。二十个 Job 最后均无活动进程。另有一次[固定尺寸粘贴超时](r28-application-matrix.md#固定-vim-原生粘贴的超时)发生在启动缩放检查之前，单独记录。

## 调用顺序能解释什么

固定 MSYS 的 [process_input_message](https://github.com/git-for-windows/msys2-runtime/blob/2e2ef940151485490aff0c7b00c00965ef7a71a4/winsup/cygwin/fhandler/console.cc#L1133-L1142) 先查看输入队列。遇到尺寸事件时，[send_winch_maybe](https://github.com/git-for-windows/msys2-runtime/blob/2e2ef940151485490aff0c7b00c00965ef7a71a4/winsup/cygwin/fhandler/console.cc#L935-L955) 查询活动窗口，尺寸变化时临时释放输入锁以发送 SIGWINCH。与此同时，[另一个控制台线程](https://github.com/git-for-windows/msys2-runtime/blob/2e2ef940151485490aff0c7b00c00965ef7a71a4/winsup/cygwin/fhandler/console.cc#L363-L389) 可以取走同一批记录。原线程恢复后在[清理路径](https://github.com/git-for-windows/msys2-runtime/blob/2e2ef940151485490aff0c7b00c00965ef7a71a4/winsup/cygwin/fhandler/console.cc#L1517-L1531)按先前的数量再读。如果队列已空，读取可能阻塞，主线程则在 select 的清理步骤等待。若新的按键先到，这次清理可能读到新按键。[早先捕获首键丢失的独立时间线](vim-msys-input-boundary.md)

这些线程栈只给出采样时的等待位置，不能单独还原之前每一次读取。当前保留活动屏原生通知次序，不修改 DLL，不重发首键，不人为延长输入等待。固定尺寸验证、Win32 子进程验证与原 DLL 编辑中缩放分别计入各自的结果。

## 复现与限定修正

[ADR-0009 决策 16](../adr/0009-r2-scope-decisions.md)保留原 MSYS、原输入和 25 秒外层监督，不把新键当作唤醒信号。修订分为两件事。

1. 成功映射的活动备用屏已知光标位置。在原生 VT 窗口输入的目标路径上仍发送 `CSI 6n`，查询可直接采用映射结果，防止在持有应用输入锁时等宿主回报。独立子进程在 Qt 尚未分派时移动光标到第 5 行第 7 列，确认迟到回复既未改写新位置，也没有产生额外请求。这项改动单独使用时，[托管十轮通过](https://github.com/JavaZeroo/termforge/actions/runs/51985459507/job/160731384154)，相同构建在本机仍有五次发键前停顿。
2. 仅在指定调用顺序下，清理读取返回已查看过的第一条尺寸。记录只保留尺寸和读取上下文，不向队列添加事件，不置位输入信号，不读出后来的按键。主屏、未启用 VT 或窗口输入、行输入均不启用。模式实际变化、额外 Peek、批次含键、尺寸或查询数不符、流读取、清空、下一次缩放和返回主屏都会使当前识别失效。[识别状态机](../../experiments/conpty/upstream/termforge_resize_ack.hpp) · [纯逻辑反例](../../experiments/conpty/resize_ack_test.cpp)

### 同一读取顺序的两个结果

Windows 11 x64 26100 的独立 C++ 诊断宿主使用与相应 Qt 任务逐文件核对过的固定后端。在自有 Job 中用原版 Vim 启动编辑，核对路径与 SHA 后，以 Frida 17.5.1 观察该应用自己的控制台调用。进入编辑前设观察握手，重绘完成后另设采集点。只读尺寸、模式和事件类型，不变更参数、返回或输入；安装观察器和握手会改变时序。它回答调用次序问题，不能替代下表无观察器的 Qt 验收。

[脱敏调用序列、二进制 SHA 与十轮结果](data/r28-resize-ack.json)中，`4226201` 最多五轮，首次停顿停止，前两轮完成，第三轮停顿。`32ac85f` 最多十轮，首次捕获竞争或首次失败停止，第二轮捕获竞争。两次共同的顺序如下。

| 选择线程 | 竞争读取线程 | 实际结果 |
|---|---|---|
| 将输入模式原样设置为 744，再 Peek 1、2048 | | 先看到 60×24，再看到 60×24 及 60×12 |
| 查询当前屏幕 | | 60×12 |
| | Read 2176 | 读到两条与 Peek 完全相同的尺寸 |
| | 连续查询两次 | 两次均为 60×12 |
| 阻塞式 Read 1 | | 旧版在观察期无返回。修订后返回 60×24，随后重绘并完成编辑 |

先前修订遇到同值的 SetConsoleMode 也会撤销识别。新修订只允许在首次 Peek 前重申完全相同的模式（含私有标志），同时把先后两种缓冲容量从相对大小收紧到实测的 2048、2176。两个线程在客户端用不同的句柄值，固定 MSYS 使用 DuplicateHandle。后端校验相同的底层读取上下文，不依据线程名或应用路径。[复制句柄](https://github.com/git-for-windows/msys2-runtime/blob/2e2ef940151485490aff0c7b00c00965ef7a71a4/winsup/cygwin/fhandler/console.cc#L4307-L4320)

### 未插桩的 Qt 验收

| 源码及托管作业 | 原 DLL 编辑中缩放 | 本机同构建 | 限制 |
|---|---|---|---|
| [eb55893](https://github.com/JavaZeroo/termforge/actions/runs/52051059109/job/160941961809) | 7/10，失败 1、2、7 | 7/10，失败 7、8、9 | 停在 VimResized 之前 |
| [4226201](https://github.com/JavaZeroo/termforge/actions/runs/52051244649/job/160942567064) | 10/10 | 另作 Win32 对照 | 通过未消除上述竞争 |
| [90e480e](https://github.com/JavaZeroo/termforge/actions/runs/52052137885/job/160945453207) | 9/10，失败 7 | 另作鼠标对照 | 仍为发键前停顿 |
| [32ac85f](https://github.com/JavaZeroo/termforge/actions/runs/52053085615/job/160948491977) | 10/10 | 10/10 | 固定 80×24 → 60×12，不推及其他应用、输入顺序或任意缩放 |

最后一行两地均逐轮核对实际 TUI、保存的 `TF_CANDIDATE_TUI` 加 LF 共 17 字节、原 cmd 的 750 以及 5 个进程的自然回收。相同 CI 作业中另十个独立 Windows QPA 会话完成固定网格中文粘贴及 22 字节写盘。独立 Win32 子进程在两地核对空队列和首键已排队两个正例，以及无首次查询、相同容量、额外 Peek、切换输入模式、容量 2177、仅改私有快速编辑位六个反例。每个场景验证后续 TUI、主屏恢复和子进程退出 37，整组 Job 24 个进程全部退出。反例必须保持普通 Win32 读取语义。早期失败保留，出现新反例或再次掉键需重开调查。

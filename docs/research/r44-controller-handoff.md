# #44 控制器返回 cmd 时的输入队列

2026-12-01 在系统 ConPTY 上做了两次定序观测。两次都在 cmd 的初始线程继续运行前，从控制台输入队列读到了完整的 `exit\r` 键记录。放行后 cmd 自然退出 0。这一顺序在本机不足以触发历史失败。原失败只记录了 close 后的 `0xC000013A`，当时的输入队列、wait 结果和 close 前退出码仍未知。[原失败记录](https://github.com/JavaZeroo/termforge/blob/cc30eabc61be20f551f50fa3c443e1b93bd81fd9/experiments/shell/results/2026-10-26-controller-exit/validation.json) · [#44](https://github.com/JavaZeroo/termforge/issues/44)

## 待检验的问题

B 子进程把控制台设为 `ENABLE_VIRTUAL_TERMINAL_INPUT`。父控制器和 cmd 都可能先于对方观察到 B 退出。此前基线在输入 `exit\r` 前只看到第一次提示符也能正常退出；提示符的绘制时刻无法确定当时输入队列中有哪些键。本批专门检验“cmd 尚未恢复运行时，整条命令已入队”这一种顺序。[既有退出端点及回放](https://github.com/JavaZeroo/termforge/blob/981089e04510fc94ccb512ae089ecabef62ed55f/experiments/shell/results/2026-10-26-controller-exit-observation/validation.json)

## 测试方法

- 基线源码为 `981089e04510fc94ccb512ae089ecabef62ed55f`，包含原工作流的 close 前观测。使用 Windows 11 Pro x64 build 26100、系统 ConPTY、WinLibs GCC 16.2.0（x86_64-w64-mingw32，POSIX/UCRT）。cmd.exe 与 conhost.exe 的文件版本均为 10.0.26100.1。
- 保留 `cmd /D /Q /K "prompt TF_CONTROLLER$G"`、子进程退出事件、32 B 输入、唯一一次发送 `exit\r`、发送后的 5 s 退出期限及 25 s 外层 Job 监督。每轮在新目录依次运行 B graceful、A phases、B closed。执行前限定一轮基线和两轮定序，遇首个偏离即停。
- 定序轮的 host 以 `DETACHED_PROCESS` 创建，等待监督进程分配 Job 并写入 `GO\n`。在 B 收全 32 B 后，暂挂本次创建的 cmd 初始线程，host 附加到该 cmd 的控制台并以只读方式打开 `CONIN$`。随后按原顺序停止并 join 子进程、写入 `exit\r`。用 `PeekConsoleInputW` 读取至多 64 条现存事件，将按下事件的字符与五个预期字符核对，再恢复 cmd。未消费或重发按键。观察最多占用原 5 s 中的 500 ms，传给最终 wait 的是剩余时间。基线沿用 `CREATE_NO_WINDOW`。

| 轮次 | B 的队列与退出 | A 自然退出 / B 关闭取消的 cmd 码 | 外层 Job 最终 active / total / terminated |
|---|---|---|---|
| 基线 | 无队列采样，close 前 0 | 0 / 91 | 0 / 11 / 0 |
| 定序 1 | 10 条输入记录，keydown 精确为 `exit\r`，close 前 0 | 0 / 91 | 0 / 10 / 0 |
| 定序 2 | 10 条输入记录，keydown 精确为 `exit\r`，close 前 0 | 0 / 91 | 0 / 10 / 0 |

两次定序轮在发出 stop **前**读到的输入模式均为 `0x200`。三轮 B 均记录了 32 B capture、子进程退出 0、join 成功、exit 实写 5 B、写入前 native wait 258、写入后 native wait 0、close 后 cmd 0，内部 Job 归零。捕获 SHA-256 均为 `ebdddc513596b1850a94bc79ad8c6f50017d760794cb5ba5bfcdc020f96b0b6f`，与历史失败相同。定序只覆盖 cmd 初始线程，观察的是队列中的键与最终退出，未测每个键在唤醒后的消费时刻。

## 来源与复验

下列 SHA-256 仅标识本批实测的文件。生成 PE 的时间戳随构建变化。

| 文件 | SHA-256 |
|---|---|
| workflow_fixture_test.exe | `3d29c96f7412c16808ec1479212e39833ce4d1f255cd0aaf592e2e7324c4887b` |
| shell_text_client.exe | `67f9d2b3438213d85541209140eacae9ada7a2cdd922ed0160feba8c9816d91c` |
| cmd.exe | `15cd209c995b7d3009c91ca40892d5b8f1fb162f3e5f10716642ea278e8e0d7b` |
| conhost.exe | `c86146188b78e484f32cc29e2331689659943b47689a85570342044f499938ac` |

在上述基线的独立 checkout 中以 `git apply --index --unidiff-zero <patch>` 应用本批探针改动。各编译单元的文本已从基线重新应用补丁后与实测源码逐一核对。[定序观测补丁](data/r44-controller-handoff.patch)

```powershell
$opts = '-std=c++20','-O1','-municode','-DNOMINMAX','-DUNICODE','-D_UNICODE','-D_WIN32_WINNT=0x0A00','-DNTDDI_VERSION=0x0A000006'
g++ @opts experiments/shell/workflow_fixture_test.cpp -lbcrypt -o workflow_fixture_test.exe
g++ @opts experiments/shell/text_client.cpp -lbcrypt -o shell_text_client.exe
```

监督入口沿用该提交 `experiments/shell/test_workflow.py` 中的 `--controller-host <fresh-directory>`、`OwnedJob.assign`、`communicate(b'GO\n', timeout=25)` 及外层 Job 回收。基线不设置 `R44_INTERLOCK`。定序时设置 `R44_INTERLOCK=1` 并使用上述 detached 创建标志。在每轮 `B graceful/queue.log`（仅定序轮）、host JSON 的 `cases`、以及 `B graceful/capture.bin` 检查表中结果。原始传输与进程标识保留在本地。

在上述三轮之前，第一次准备测试用了未经适配的 winpthreads `std::thread::native_handle()`。B 已捕获 32 B，在 receiver 收尾时以 19 退出，wait 和 cancel 均返回错误 6，host 退出 18，外层 Job active 0。该次没有到达 cmd 交接。补丁通过 `pthread_gethandle` 将线程标识转换为 Win32 HANDLE，随后执行预定三轮。

## 尚待回答

原运行使用另一份二进制，历史对照回放记录的系统 build 为 26200。此次使用观察版、不同工具链和控制台观察者。至今缺原次失败在交接时的实际输入、cmd 的 native wait 与 close 前退出码，单凭旧记录无法确定原因。已在 2026-11-17 至 12-01 创建、最终为 failure 的 build.yml 与 core-candidate.yml 作业中检索 Windows 最后一次尝试的日志，22 份均未列出此 controller 用例的同类失败。该检索范围不含后续重试为绿的早期尝试。新的同类失败应优先读取当轮的 `workflow-controller/run-*/validation.json` 并保留同轮 capture、wait 与回收端点。

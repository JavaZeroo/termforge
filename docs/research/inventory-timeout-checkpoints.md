# Inventory 纯夹具超时阶段观测（#40）

## 已知与未知

[原 CI 40244057401](https://github.com/JavaZeroo/termforge/actions/runs/40244057401) 的 Windows Server 2025 `ime_inventory` 在 `WorkerContract.test_failed_final_progress_cannot_return_complete` 抛出 `TimeoutExpired`，保留原 10 秒。该作业镜像为 `windows-2025-vs2026 / 20261021.278.1`，整套件 45.07 秒。原日志没有子进程启动、AST 或 worker 失败路径的阶段原件，不能据后续快速通过判断原先卡住的调用点。

`b9abcab` 已为纯夹具增加 GO 前 OwnedJob、启动就绪及最终 AST/进度结果。但结果由最后一条 stdout JSON 返回；若在 GO 后、最终 JSON 前超时，`outcome=null`，此前的 AST/进度位置仍会丢失。这里补的是这个观测缺口，**没有确定原 CI 超时的根因，#40 继续开放**。

## 合同

只执行 AST 中选定的定义及 `powershell` 操作边界，系统 inventory worker 的环境守卫、IME、DISM、语言准备和输入桌面均不执行。worker 产品代码未修改。

- 原 10 秒总期限不变，包含 Python 启动 PowerShell 到完成；当前修订的所有清理等待共享另外 5 秒总期限。初版代码曾分别给予 communicate/drain 各 5 秒，不能将初版证据解释为已遵守此共享预算。
- 仍先将自有 PowerShell 纳入 kill-on-close Job 再释放 GO。
- 子进程以 CLR 文件 API 写固定阶段：就绪、GO、AST 前后、worker 进入、`started/ended/failed` 回调及 worker 返回。写入不加载模块、不查询环境。
- 父进程清理后最多读取 4097 字节探测上限，只公开不超过 4096 字节、32 行的 ASCII 白名单阶段和非递减毫秒数。未知阶段、非法数值、截断、超限或读取失败不公开原文，保留 `missing/unavailable`。
- 阶段表示已观察到边界，不能证明下一条具体调用正阻塞。子进程 stopwatch 与父进程启动计时各有起点，不能混为同一时间线。
- 超时继续抛原 `TimeoutExpired`；观察和回收成功不转成业务通过，也不补造尚未发生的 `failed`、最终 JSON 或 `complete`。

## 验证

[初版脱敏结果](https://github.com/JavaZeroo/termforge/blob/1f8bf759a051f8c5872359ccb5433873666e2dde/research/ime/results/2026-10-26-inventory-timeout-checkpoints/validation.json) 记录该次固定源码哈希和以下对照；它不覆盖下节新增的清理修订，原件与哈希不改写：

1. 正常纯 AST 三个 fresh 子进程均返回 `status=failed`、`started/ended/failed`，阶段完整；退出 0 是抽取 AST 夹具的进程结果，不能当成 worker 业务成功。进程已 reap、stdout/stderr 已 drain、自有 Job 0。
2. 在实际同一 Try AST 的 `ended` 回调中受控挂起，仍按原 10 秒超时，最后阶段为 `progress-ended`；`outcome=null`，没有伪造 `progress-failed`。清理后进程 reap、流 drain、Job 0。
3. 相同带阶段记录的纯 AST 生产端换回 `65988f5` 的原父 runner，同样超时；已回收临时文件确实存在 `progress-ended`，旧父记录却不包含阶段观察。这是观测缺口的反事实，不是原 CI 原因的复现。
4. 原完整 `ime_inventory` 命令 54/54 通过；额外反例覆盖丢失、权限错误、截断、非 ASCII、未知阶段、时间倒退、格式和大小上限。原 GO 前超时仍保留 `missing`，不能误报已进入 AST。

```powershell
python -m unittest research.ime.test_hosted_inventory research.ime.test_prepare_hosted research.ime.test_product_ime -v
```

这些结果不建立启动性能、永久无超时、真实 IME 或完整 R2 验收。下一次 hosted 失败若留下阶段，可据此构造更窄的复现，再决定产品或测试修复；历史没有的阶段仍为未知。

## 清理修订补充

PR 审查另发现初版父 runner 的 `job.close()` 异常会覆盖原 `TimeoutExpired`，并跳过检查点读取和最终摘要；accounting 与 terminate 在同一个 try 中也使计数查询失败时漏掉终止尝试。新增 mock 真实调用边界先确认这两个失败，再分别保护 accounting、terminate、kill、communicate、drain、close、最终 reap、检查点和摘要输出。清理只公开固定阶段及错误类型/数值码，异常消息不进入摘要；原异常对象继续抛出。

所有 communicate/drain 等待使用同一 5 秒清理截止时间；原 10 秒业务截止时间保持不变。首次计数查询失败保留 `null`，不能以随后回收补成零；计数的布尔值和非法结构也不作为真实 Job 观测。正常 AST 已输出最终报告时，只要清理失败、未知或进程/流未回收，runner 仍以 `fixture_cleanup_failed` 失败。摘要输出本身失败也不能替换原超时。

本修订只运行有针对性的 4 项清理反例、2 项检查点 parser 测试及一次真实正常 AST。真实 AST 保留 `started/ended/failed`，进程与流已回收、自有 Job 0、`cleanup_complete=true`。共享预算的受控计时反例确认 communicate 剩余 1 秒后，drain 只能得到 0 秒。没有将初版 54/54 记录重写成当前源码的完整验证；当前完整回归以本修订的 PR CI 为准，#40 历史超时根因仍未知。

```powershell
python -m unittest research.ime.test_hosted_inventory.LifecycleCleanupFailures research.ime.test_hosted_inventory.FixtureCheckpoints -v
python -m unittest research.ime.test_hosted_inventory.WorkerContract.test_failed_final_progress_cannot_return_complete -v
```

## 2026-12-02 同类超时与报告出口

Windows Server 2025 上的 `df43690` 再次命中相同的 10 秒期限，58 项测试中其余 57 项通过。父进程在 0.421 秒观察到就绪。夹具自己的时钟记录 AST 结束为 48 毫秒，`progress-failed` 为 478 毫秒，`worker-returned` 为 479 毫秒。截止时 PowerShell 仍在运行，CPython 3.12.10 在等待 stdout 读取线程结束时抛出超时。监督 Job 回收后从 2 个活动进程降至 0，清理成功。[原始作业](https://github.com/JavaZeroo/termforge/actions/runs/46869013201/job/143417906826) · [CPython 3.12.10 的 Windows 管道读取](https://github.com/python/cpython/blob/v3.12.10/Lib/subprocess.py#L1627-L1634)

该次日志中的 `partial_stdout_bytes=0` 来自旧包装，它将异常未提供 stdout 的情况也记为零。旧夹具只执行工作脚本的 try/catch，最后自行通过 PowerShell 管道输出测试结果。工作脚本的 `report/emitted` 未在这条夹具路径上执行。旧工作脚本在另一条流上执行零字节写入并 flush，该检查点也无法确认 JSON 内容已写至这条流。本次自然失败只能定位到最后一个已记录边界之后，JSON 构造、序列化、实际写入和进程退出均没有分阶段观测。在同一 Git 提交上，本地 Windows 上的原 58 项复验全部通过。[原版夹具](https://github.com/JavaZeroo/termforge/blob/df43690/research/ime/test_hosted_inventory.py#L516) · [原版工作脚本](https://github.com/JavaZeroo/termforge/blob/df43690/research/ime/inventory_worker.ps1#L138)

修订后，纯夹具在构造及序列化报告后分别记录阶段，与真实工作脚本共用 stdout 写入函数。该函数把实际 UTF-8 JSON 和原有 Windows 换行写入同一个流，flush 返回后才发出 `report/emitted`。夹具另记录该函数返回。父进程分别记录超时异常提供的字节数和清理后实际读完的字节数。前者缺失或后者未完全读完时，对应项为 `null`。

| 受控验证 | 观测 |
| --- | --- |
| 正常完成最终进度写入失败的夹具 | 收到预期业务状态 `failed` 和三个进度状态。报告构造、序列化、发出与写入函数返回四个阶段完整。 |
| 在 `progress-ended` 注入停顿 | 保留原超时。后续报告阶段尚未执行，完全排空后读到 0 字节。 |
| 在真实报告 flush 和写入函数返回后注入停顿 | Windows 本地固定样本在期限到达时进程仍在运行，异常未提供 stdout，清理后实际读到 299 字节。原超时仍向上抛出，监督 Job 活动数归零。 |
| 中文与非 BMP 字符的序列化 | 原 PowerShell 管道和新输出均产生同一行 UTF-8 JSON，确认无 BOM，换行为 CRLF。 |

两个停顿均为合成控制，同一次测量保留 10 秒业务期限及 5 秒共享清理预算。此前自然超时在最后一个检查点后的具体停顿仍未定位。[固定夹具与反例](../../research/ime/test_hosted_inventory.py) · [#40](https://github.com/JavaZeroo/termforge/issues/40)

## 2026-12-02 当前 10 秒入口复验

复验以 `6c0036d` 的 `WorkerContract.test_failed_final_progress_cannot_return_complete` 为准，未注入停顿。固定本机串行三次，托管采用保留完整阶段的三份独立作业，其中两份已存在，只补一次只读 inventory。三个托管环境均为 `windows-2025-vs2026 / 20261123.321.1`。第一份作业与 main 的夹具、worker Git blob 完全相同。表中就绪和总时长取自父进程，两个阶段取自夹具自身的毫秒时钟。[固定源码](https://github.com/JavaZeroo/termforge/tree/6c0036d/research/ime)

| Windows 托管作业 | 父进程就绪 / 总时长（秒） | worker 返回 / stdout 写入函数返回（毫秒） | 清理后 stdout |
| --- | --- | --- | --- |
| [92a0228 独立只读盘点](https://github.com/JavaZeroo/termforge/actions/runs/46872985707/job/143431764234) | 7.094 / 8.437 | 291 / 1317 | 302 B |
| [6c0036d main 盘点](https://github.com/JavaZeroo/termforge/actions/runs/46873371016/job/143433116563) | 2.109 / 3.734 | 332 / 1583 | 302 B |
| [6c0036d 独立复验](https://github.com/JavaZeroo/termforge/actions/runs/46878724366/job/143451757107) | 2.079 / 3.704 | 307 / 1606 | 302 B |

三份均读到预期的业务结果 `failed`，PowerShell 正常退出 0，流已排干，Job 活动进程为 0。本机同一提交、CPython 3.12.16、Windows PowerShell 可执行文件版本 10.0.26100.8972，三次总时长为 0.468、0.344、0.328 秒，均完成相同阶段和回收。main 的 Windows 普通回归中 `ime_inventory` 套件也通过，44.15 秒为整套用时。[main 普通回归](https://github.com/JavaZeroo/termforge/actions/runs/46873370989/job/143433116585)

在原失败后、2026-12-02 11:23:45–12:09 UTC 创建的 11 次普通 Windows 回归中，4 次沿用旧夹具，7 次使用新观测。逐份核对 CTest 输出，11 次的 `ime_inventory` 均通过。[首份 Windows 作业](https://github.com/JavaZeroo/termforge/actions/runs/46870954886/job/143424671553) · [窗口内最后创建的 Windows 作业](https://github.com/JavaZeroo/termforge/actions/runs/46877943233/job/143448983978)

其中一份普通回归的整套任务因图像参考和窗口 Find 用例失败，归档保留了此 IME 单例的完整输出。同一夹具 0.172 秒就绪，总用时 1.547 秒，写入函数在夹具时钟 1360 毫秒处返回，排干 302 B，退出码 0。[该次普通作业](https://github.com/JavaZeroo/termforge/actions/runs/46876667381/job/143444575255) · [含 LastTest.log 的归档](https://github.com/JavaZeroo/termforge/actions/runs/46876667381/artifacts/15601417217)

独立的管道持有控制在正式夹具写入结果后启动一个继承标准流的 PowerShell 后代，随后让原 PowerShell 正常退出。后代仍存活时，父进程在同一 10 秒期限等待 stdout 线程超时，`exit_at_timeout=0`，异常未提供部分 stdout。清理后实读 298 B，Job 活动数由 2 降至 0。前节的“写完但原进程仍在运行”控制则留下 `exit_at_timeout=null` 和 299 B。这两个受控样本验证了观察值能区分两类进程状态。触发重开的实际失败属于截止时原进程仍在运行的一类，旧夹具没有实际报告发出的记录。[重开样本](https://github.com/JavaZeroo/termforge/actions/runs/46869013201/job/143417906826)

以“当前原 10 秒夹具通过”为口径，本批自然复验通过。以“已定位并消除自然超时根因”为口径，仍缺一份在自然超时时记录了新报告阶段的样本。若再次出现该测试自身的 `TimeoutExpired`，应保留作业、最后的报告阶段、`exit_at_timeout`、两个 stdout 计数及 Job 回收结果。[原关单条件](https://github.com/JavaZeroo/termforge/issues/40#issuecomment-6554925793)

## 报告构建后再次超时

[Windows 常规调度](https://github.com/JavaZeroo/termforge/actions/runs/52067811125/job/160995416968)在 `b39e215` 再次触发 `WorkerContract.test_failed_final_progress_cannot_return_complete` 的原 10 秒期限。142 项中只有 `ime_inventory` 失败。父进程 0.312 秒就绪，10.093 秒收到 `TimeoutExpired`。夹具内的 `progress-failed`、`worker-returned`、`report-built` 分别在 715、716、720 毫秒完成。没有序列化结束的记录。截止时 `exit_at_timeout` 和 `partial_stdout_bytes` 均为 `null`，清理后排干 0 字节。进程仍在运行，Job 活动数从 2 降为 0，回收退出码 99，流已排干，清理无报错。

[复验前登记的计划](https://github.com/JavaZeroo/termforge/issues/40#issuecomment-8113960816)保留原 10 秒执行和共用 5 秒清理。旧版 `a1cdeab` 的测试文件和 worker 与失败提交的 Git blob 一致。[新版 035c1a8](https://github.com/JavaZeroo/termforge/commit/035c1a8ff0a441e156b0a5bf0a8869b344acd007)只修改合成夹具。用模块名限定内置 `Microsoft.PowerShell.Utility\ConvertTo-Json`，单独记录命令就绪。限定自动加载为 `ModuleQualified` 的独立反例中，Utility 尚未加载时短名称无法解析，限定名称可用。这个控制说明两条解析路径有区别，不能解释旧进程的全部等待时间。

[逐次时间、阶段和原件身份](data/r40-report-checkpoints.json)保留全部预定样本。父进程的就绪和总耗时以秒计，夹具内的检查点用独立时钟，单位为毫秒。每组按预定次数结束。两次托管盘点均只读，六个实际操作完成，`real_ime_workflow_verified` 仍为假。

| 样本 | 父进程就绪 / 总耗时 | 构建 / 命令就绪 / 序列化 / 写入返回 | 排干字节数 |
| --- | --- | --- | --- |
| 本机旧版 1 | 0.203 / 0.328 | 69 / 无此观测 / 116 / 125 | 298 |
| 本机旧版 2 | 0.188 / 0.313 | 65 / 无此观测 / 111 / 120 | 298 |
| 本机旧版 3 | 0.188 / 0.313 | 74 / 无此观测 / 118 / 127 | 298 |
| 本机新版 1 | 0.219 / 0.344 | 72 / 97 / 118 / 126 | 298 |
| 本机新版 2 | 0.203 / 0.328 | 73 / 98 / 121 / 130 | 298 |
| 本机新版 3 | 0.171 / 0.296 | 64 / 89 / 109 / 118 | 298 |
| [托管新版 1](https://github.com/JavaZeroo/termforge/actions/runs/52069962771/job/161002295002) | 1.796 / 3.218 | 307 / 601 / 1320 / 1402 | 302 |
| [托管新版 2](https://github.com/JavaZeroo/termforge/actions/runs/52070151012/job/161002898490) | 1.765 / 3.140 | 261 / 536 / 1241 / 1323 | 302 |

本机使用 Windows 11 x64 26100.9711、Windows PowerShell 可执行文件 10.0.26100.8972 和 CPython 3.12.16。托管镜像为 `windows-2025-vs2026 / 20261213.340.1`，CPython 3.12.10。两份独立盘点实读系统 26100.34034、PowerShell 5.1.26100.34029。八份单例均记录 `started → ended → failed`，子进程退出码 0，Job 活动数 0。原先的 ended 后停顿、发出后仍存活、错误与清理反例也通过。[同提交常规调度](https://github.com/JavaZeroo/termforge/actions/runs/52069935396/job/161002205400)通过 142 项，其中 `ime_inventory` 整套 45.50 秒。常规日志只有系统 10.0.26100 和镜像标识，没有单例时间、系统修订号及 PowerShell 实读版本。

当前路径已通过原期限。历史根因仍未知。若再次超时，保留同一组阶段、进程、字节和清理数据。命令就绪之后仍可能在序列化、阶段写入或进程调度上等待。若超时前已记录命令就绪，仅用模块发现无法解释这次超时。

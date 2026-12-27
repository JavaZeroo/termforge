# 八个接收端的微软拼音复验

[Windows 11 原有基线](r155-native-eight-tab-workflow.md)给出了逐目标输入、本机候选窗和回收记录。本次在 GitHub 托管 Windows Server 2025 的隔离桌面上，对新的自主 C++、Qt Widgets 6.10.3 和固定 ConPTY 组合复验相同交叉。测试入口为 [qt_native_ime_tabs_test.exe](../../src/qt/ime_native_tabs_test.cpp)，最终包的默认入口另行验证。

## 环境及检查方法

[源码 720a9a5](https://github.com/JavaZeroo/termforge/commit/720a9a50dcb26080f6d180272d69088694cfd0d2) 的 [CI 日志](https://github.com/JavaZeroo/termforge/actions/runs/52065604623/job/160988382749)中，输入法步骤完成，独立的离屏查找和原生菜单测试失败，见[按键与查找](r30-terminal-keys.md)。以下结果仅对应输入法步骤。

* 运行器镜像 `windows-2025-vs2026`，版本 `20261213.340.1`，窗口 96 DPI。观察器 SHA-256 为 `6b494173fc19e8ff93b1cece6dfcde22ca9a25e6db785e6dbbfffe81960ed7c8`。`ChsIME.exe` 10.0.26100.33648 的 SHA-256 为 `581362ddfb1230394900efee9a23194422b14b3ca8c111f00b90e23d3112c4b9`。
* [准备步骤](../../research/ime/prepare_hosted.ps1)仅在本仓库的一次性 Windows 运行器启用已有配置。[驱动程序](../../tools/qt_hosted_pinyin.py)核对前台进程、GUI 线程焦点、当前语言 0804 及活动输入法配置 `{FA550B04-5AD7-411F-A5AC-CA038EC515D7}`。仅注册语言不算激活。观察器没有尝试激活提供程序或修改输入上下文。
* 用系统鼠标双击 A 的合成表情并用 `Ctrl+Shift+C` 复制。粘贴前核对剪贴板序号和拥有者，最终以 B 的独立文件验证实收。通过 SendInput 依次发送 N、I、H、A、O 五个虚拟键触发预编辑。在线观测 Qt 事件，另从各个子进程的 `ReadConsoleW` 结果得到 UTF-8。两条路径分开判断。

| 目标和动作 | Qt 事件和页面 | 独立文件十六进制 | 退出 |
|---|---|---|---|
| A 组合中切到 B，回来后再次组合，Esc、Ctrl+C | 第一次向原目标提交 `ni'hao`，第二次取消 | `6e692768616f03` | 0 |
| B 粘贴后组合，持续输出，增宽增高，按一次空格 | 预编辑 6 字节一直保留，先收到 🙂，空格后只提交一次「你好」 | `f09f9982e4bda0e5a5bd` | 0 |
| C 组合中关闭 | 控件收到一次拉丁文字提交，焦点转到 D | 空 | 91，取消 |
| D 组合时接收端自行退出，然后切回 A | 退出时仍有预编辑。切走时原控件收到一次拉丁文字提交 | 空 | 23，自然 |
| E–H 保持后台 | 无提交 | 四个空文件 | 各 0 |

B 初始 88×21。回看滚动条出现后为 87×21，末行 `seq=120` 已出现且没有待处理的尺寸请求。随后变为 98×23。三个阶段观测的 Qt 输入法锚点分别为 (112,188)、(112,584)、(112,584)。八个内层 Job 均到达 EOF，回收时无残留，外层 Job 总进程 18，活动和强制终止均为 0。D 的非零自然退出没有模拟后端读写故障。

## 工程包默认入口

[同一源码的八会话检查](https://github.com/JavaZeroo/termforge/actions/runs/52070344681/job/161003496433)与[在独立运行器还原后的检查](https://github.com/JavaZeroo/termforge/actions/runs/52070344681/job/161006879997)分别使用测试程序和默认入口。后者取 `59174fe` 的同一工程 ZIP，使用 [两页真实 cmd 和独立接收端](../../tools/qt_archive_pinyin.py)。从空目录运行 `termforge_qt_shell.exe`，未修改程序或 DLL。只在临时工作区记录合成输入。输入法仍为上述版本和哈希。可按[逐阶段样本](data/r35-same-archive.json)核对。

在第二页组合输入后，初始格 (10,9) 的墨迹从 0 增至 232 像素。接收端输出把光标移至 (18,13)，旧位置恢复，移动后和缩小时新位置都为 232 像素。网格依次为 78×24、74×22 和 78×24。空格提交后墨迹归零。独立接收端读到 `e4bda0e5a5bd`。再次组合后按 Esc，墨迹消失且没有提交字节。第三次组合后单击第一页，原页接收 `6e692768616f`，第一页无额外输入。退出前恢复原语言，外层 Job 共 7 个进程，结束时活动和强制终止均为零。八个采样点都没有取得候选框矩形。

[前次还原失败](https://github.com/JavaZeroo/termforge/actions/runs/52068424108/job/161002395487)发生在启用语言服务之后，首次自然启动的私有桌面未在原 500 ms 内确认消失。当时尚未进入包内输入法检查。未确定具体持有者。现在先完成私有桌面检查和清理，再在一次性运行器上配置输入法，用同一哈希的 ZIP 单独启动，不延长清理期限。

## 观测局限与失败保留

[`5b2a9ae` 的八会话检查](https://github.com/JavaZeroo/termforge/actions/runs/52085647514/job/161052368259)和[同包恢复后的默认入口](https://github.com/JavaZeroo/termforge/actions/runs/52085647514/job/161057562764)另对照物理命中、输入站点与系统输入服务的顶层窗口。只在一次性运行器上查询三个已限定系统路径的提供程序，不读取标题或内容。八会话的 32 个采样点和默认入口的 8 个采样点中，仅观察到 `ctfmon.exe` 的 `CicLoaderWndClass`，不可见、物理点未命中。未获得可核对的候选窗坐标。这里的计数只适用于上述两次检查。

* [首轮](https://github.com/JavaZeroo/termforge/actions/runs/52062218660/job/160977646958)能确认活动配置，双击复制未成立。改为分隔两次真实点击后逐项检查选区及拥有者。[第二轮](https://github.com/JavaZeroo/termforge/actions/runs/52063995973/job/160983306638)在 B 输出期间过早检查末行。120 次带间隔的写入不能以固定等待一秒判定完成，现以末行标记和网格状态同步。
* B 的组合、输出、缩放、提交四点均未采集到符合条件的 TextInputHost CoreWindow 物理矩形。Qt 锚点不能证明候选窗位置，也不能据空集合断言系统没有显示候选。Windows 11 的既有候选窗结果保留原配置身份，未移作当前包结果。
* 未验证不同词库、其他语言、九个及以上目标或本次工程包的物理 144 DPI。另见[工程 ZIP 及保留项](r35-engineering-archive.md)。

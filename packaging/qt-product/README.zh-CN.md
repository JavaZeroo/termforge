# TermForge 本地终端试用指南

这份 Windows 11 x64 工程候选用于验证 R2 的本地终端。它使用自主 C++ 核心、Qt Widgets 和随包的固定 Microsoft ConPTY。请用可丢弃的测试文件试用。R2 尚未完成最终验收。

## 第一次启动

1. 将整个压缩包解压到新的空目录，保留子目录。不要直接在压缩包里打开程序，也不要与旧版混装。
2. 双击根目录的 `termforge_qt_shell.exe`。窗口标题为 **TermForge — local shells**。首个标签在当前用户主目录启动系统 `cmd.exe /D`，跳过 cmd 的 AutoRun 命令。
3. 输入 `set /a 731+19` 并按回车，应看到 `750`。点右上角的 **+** 新建另一个 cmd，切回第一个标签可以继续使用原来的会话。
4. 输入 `exit` 正常退出当前 shell。所有会话自然结束后窗口会退出。点标签的关闭按钮或关闭窗口会终止相应会话及其子进程，请先保存文件。

## 常用操作

| 操作 | 方法 |
| --- | --- |
| 查看历史 | 滚轮滚动，`Ctrl+Shift+Home` 到保留的首行，`Ctrl+Shift+End` 回到底部。输入普通字符也会回到底部 |
| 复制 | 拖选后按 `Ctrl+Shift+C`、`Ctrl+Insert` 或 `Shift+Delete`。双击可选词，三击可选行。接管鼠标的应用可能收走这些操作 |
| 粘贴 | 核对目标标签后按 `Ctrl+Shift+V` 或 `Shift+Insert`。多行内容会请求确认，粘贴可能立即执行命令。`Ctrl+V` 发送控制字符 |
| 查找 | 按 `Ctrl+Shift+F` 或在终端右键菜单中点 **Find...** 打开字面查找。`F3` 和 `Shift+F3` 切换匹配项，`Esc` 关闭查找栏。随后可用 `Alt+F3` 和 `Alt+Shift+F3` 前后查找。使用微软拼音时，若快捷键无效，可用鼠标点菜单项，或切换到英语（美国）键盘再试 |
| 清屏 | `Ctrl+L` 将主屏正文移入保留历史并回到左上角。在备用屏不清除应用内容 |
| 微软拼音 | 在固定测试输入法下，空格确认候选，`Esc` 取消组合。切到另一个标签时，原标签可能收到尚未选词的拼音。请先确认或取消组合。关闭标签时取消未提交的组合 |
| 菜单 | 右键或 `Shift+F10` 打开当前终端菜单，`Esc` 关闭 |
| 组合键前缀 | `Ctrl+T` 会保留下一组按键，管理命令尚未实现。再按一次 `Esc` 可结束等待 |
| 调整文字大小 | 在当前标签按 `Ctrl+-` 缩小、`Ctrl+=` 放大，或在终端菜单选择 Zoom Out、Zoom In。每次 1 pt，初始 11 pt，最小 2 pt。终端会通知应用调整行列数 |

这个入口只提供本地 cmd 标签。它不保存会话供下次启动恢复，也不包含 SSH、SFTP、分屏或 Vim。示例中的命令由本机实际执行。同一 ZIP 的两档 DPI 和系统输入检查使用一次性托管 Windows。本机 Windows 11 的 96 DPI 验证使用独立非输入桌面。干净 Windows 11 和该系统的同包 144 DPI 仍未验证。支持的文字、输入模式、应用版本、显示验证和已知差异见随包的 [FEATURES.md](FEATURES.md)，请查看其中的 C++／Qt／固定 ConPTY 部分。历史 Win32 和 Alacritty 的验证范围另列。

## 启动失败或显示异常

- 先确认解压完整。根目录应有 Qt 动态库，`platforms` 下应有 Windows 平台插件，`assets/fonts` 下应有 Roboto Mono，`conpty-backend` 下应有成对的 `conpty.dll` 与 `OpenConsole.exe`。缺少或损坏时，重新解压同一个包，勿单独替换 DLL。
- 字形依赖系统提供的回退字体。反馈时请附 Windows 版本、显示缩放、应用名、最小可复现输入和错误原文。请去掉用户名、路径、私有会话、凭据及剪贴板内容。
- `product-manifest.json` 记录源码提交和随包文件的 SHA-256。若另有可信的 ZIP 校验值，可先在 PowerShell 用 `Get-FileHash -Algorithm SHA256` 加 ZIP 路径核对。随包清单可以发现文件损坏，不能单独证明下载来源。
- 有相同提交的源码和 Python 时，在仓库根目录运行 `python -m tools.stage_qt_product verify --staging "解压目录"` 检查完整文件集合。构建与诊断步骤见该提交的 `src/qt/README.md`。

项目及依赖说明见根目录的 `LICENSE`、`THIRD-PARTY-NOTICES.txt`、`QT-THIRD-PARTY-NOTICES.txt` 及对应许可文件。本包仅用于工程验证，尚未完成公开分发审查。

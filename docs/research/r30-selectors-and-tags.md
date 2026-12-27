# 变体选择符、连接控制符及表情标签

## WindTerm 2.7.0 实测

Windows x64 发行文件清单的 SHA-256 为 `e459adf2f12adb6a1b7f55e66a9da1c22794185e66e848057d21e0c60d669203`。每份夹具独立运行两次，使用全新临时配置、非输入桌面、91×25 窗口及回环 Telnet。每个会话均从独立对端记录写入和收到的字节，另取活动文档的 `lineText(row - 1)`。两轮逐项相同，退出后各自 Job 活动进程为零。

每个样本以 CUP 和五个 ASCII 字节 `TFnn|` 开始，末尾为 `|Z`。在后缀前查询光标。前三份夹具对每个样本分别整段发送、把正文的 UTF-8 拆成单字节写入、在每个标量后查询光标。写入边界是发送端记录，无法据此判断接收端每次读取的长度。

| 输入 | 观察 |
| --- | --- |
| [文本形式和连接控制符](../../research/ui/fixtures/2026-12-26-text-presentation.json) | 心形、笑脸后加 VS15 保留原步进。A、U+200C、B 合占三列。葛加 U+E0100 占两列。 |
| [变体选择符](../../research/ui/fixtures/2026-12-26-variation-selectors.json) | A 和 B 之间的 VS1、VS14、VS256 或连续 VS15 / VS16 均不增加列数。 |
| [表情序列](../../research/ui/fixtures/2026-12-26-emoji-sequences.json) | 英格兰旗、带肤色的食指、带肤色的程序员、彩虹旗依次占 8、3、7、5 列。白旗 U+1F3F3 在 VS16 之前已占两列。 |
| [完整范围](../../research/ui/fixtures/2026-12-26-unicode-range-sweep.json) | 在 21 个独立行中核对 16 个 BMP 选择符、240 个补充选择符、96 个标签字符及三组对照。每一行另以 `gotoPosition(lineStart(i)+1)`、`selectLine()`、`selectionText()` 核对。除最后一行外，整行选择含结尾 LF。 |

BMP 选择符和标签字符的文本均与输入相符。标签每个占一列。补充选择符在两种文本 API 中均只剩低 16 位。夹具的 `line_text` 和 `selection_text` 保留原版结果，`product_text` 只在原文受损时出现。该观察不涉及原版系统剪贴板和字体选择。

## 产品合同

按 [ADR-0009 决策 15](../adr/0009-r2-scope-decisions.md) 保留输入字节对应的完整标量。Unicode 15.0 宽度表只对有观测的范围扩展。独立核心的 strict 与 recovery 将整段、原始写入和逐字节分块分别重放，检查正文和各行末尾空白。经固定 ConPTY 的 Qt 测试另外逐字节核对实际回复、子进程所读、拖选及系统剪贴板。表情夹具中的 `emoji_cluster_cells` 是 TermForge 已确认的双击策略预期，按实测列数建立，未借作原版鼠标事件记录。字形支持、孤立不可见选择符及其他格式控制符不由这些检查推定。

[Windows QPA 和实际系统剪贴板](https://github.com/JavaZeroo/termforge/actions/runs/51983462032/job/160725046004)对四组共 57 行逐行核对，读回完整的补充平面标量。客户区字形的直接归属另见[固定 12 行的绘制布局](r30-native-glyphs.md#直接核对绘制使用的字形)，不将空白选择符的格数或复制成功解释为任意字体都支持该表情。

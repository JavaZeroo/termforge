# 0009 R2 范围与验收决策

状态：已由用户确认（2026-10-30）。

本文记录一次集中决策，避免这些结论散落在 issue 评论里。

## 决策 1：采用 margin 补丁版的固定 ConPTY（后端）

**结论**：R2 的产品后端采用**随包固定、带 margin 补丁的 Microsoft ConPTY**。

**依据**：系统 ConPTY 1.25 在从备用屏返回主屏时不给主屏重下发滚动边距，导致主屏内容错位（实测序列 `REGION_A/REGION_B/REGION_CIXED`）。把同一份 175 字节源喂给自主核心，末屏与 `margin_checks.py` 的 `required` 逐行一致，说明差异只在后端。

**影响**：#41 的"差异裁决"落在"后端缺陷"这一侧；#47 的固定后端路线成为唯一产品路径。

**代价**：需维护一个 patch 分支并跟进上游安全更新；分发体积增加；需保留 MIT 许可与来源记录。

## 决策 2：Server 2022 句柄基线改为记录制

**结论**：`windows-2022-conpty` 不再以"句柄零增长"为门槛，改为记录计数。

**依据**：#21 证明该平台每个会话在宿主进程多复制一个 Job 句柄，且**不是我们的句柄**（`session_job` 每轮正确关闭）；Win11 上 5 轮持平。

**影响**：该基线由"必然红"变为"可判读的记录"，其余契约（就绪、回声、尺寸、子进程回收、退出码、记录数）保持严格。

## 决策 3：性能预算采用「回归型」而非绝对值

**结论**：R2 只用"相对已记录基线的变差"作为预算，不设绝对数值，也**不宣称与 WindTerm 性能等同**。

**理由**：目前只有诊断样本（启动 p50/p95、字素吞吐、repaint 批量等），没有受控基线与批准的绝对阈值；WindTerm 的内部耗时无法测量。

**影响**：性能守卫只防回归；绝对值预算留待有受控环境时另行确认。

## 决策 4：R2 不验收跨显示器迁移

**结论**：R2 范围限定为**单显示器 96/144 DPI**；窗口跨屏迁移、真实多屏 DPI 迁移推迟到 R4。

**影响**：#31 在 R2 保持挂起并在文档中写明范围；R4 需要有真实环境才能验收。

## 决策 5：R2 交付范围 = 终端基础 + 已知差异清单

**结论**：R2 交付只覆盖**本地终端基础**（不含 SSH/SFTP），并以"已知差异清单"随附，明确列出未实现与未验证项；不宣称日常可用或与 WindTerm 对等。

**影响**：#35 的交付门槛据此改为"基础能力 + 透明清单"，而不是"全部 R2 issue 关闭"。

## 明确记录为「未知、不猜」的项

下列条目记录决策时尚待核对的行为。后续对照及产品支持范围以[当前能力矩阵](../FEATURES.md)和各责任 issue 为准。

- Qt 入口的 `Ctrl+字母`（现契约只允许 Ctrl+C）；
- `DECSTBM` 光标归位方式（现按参考实现归位屏幕原点）；
- 隐藏单元格的复制语义（现保留文字）；
- 暗色与上划线的渲染表现（现只实现状态）；
- 产品 recovery 路径的 `DA1`、`DA2`、`OSC 10/11` 回复仍未实现；后续 #272 只为 strict/replay 加入 `DA1 = ESC[?6c`，不代表产品已支持或原版等价。

## 决策 6：原版缺陷的修正确认（2026-11-01）

**结论**：采用随包固定 ConPTY 后，主屏 margin 的显示**优于原版观察到的错位**（原版与系统 ConPTY 都出现 `REGION_CIXED`，固定后端恢复 `REGION_C`/`REGION_D`/`BOTTOM_FIXED`）。该差异登记为**经用户确认的原版缺陷修正**，不作为与原版的差异缺陷。

**依据**：

- 原版观察：`docs/research/windterm-styled-margin-reference.md`（固定 211B 样式/切屏输入下，原生与 UI 文字均含 `REGION_CIXED`）；
- [后端对照](https://github.com/JavaZeroo/termforge/blob/1f8bf759a051f8c5872359ccb5433873666e2dde/experiments/conpty/results/2026-10-26-margin-backends/validation.json)。
- 用户确认：2026-11-01「windterm 如果有问题那就需要进一步处理即可，选 A」。

**边界**：

- 仅覆盖该固定场景与主屏 margin 的可见性；不外推为所有 margin/SSH/其他平台行为；
- 原生 `CHAR_INFO` 的可见性差异仍按 ADR-0007「已知差异」单独保留，不因本决策而视为修复；
- 若后续发现原版行为与该观察不一致，本决策需重新提交确认。

## 决策 7：三项历史可靠性事件的结项条件（2026-12-01）

用户在了解三项原始失败缺少关键现场记录后确认：「只要现在没有问题，那就可以关闭对应issues了」。适用范围为 [#44](https://github.com/JavaZeroo/termforge/issues/44) 的 cmd 自然退出、[#80](https://github.com/JavaZeroo/termforge/issues/80) 的四 shell 退出及 [#99](https://github.com/JavaZeroo/termforge/issues/99) 的剪贴板占用重试。按各自保留的输入、期限、退出和回收判据，在当前提交核对实际运行结果。通过的项可关闭，在 [#38](https://github.com/JavaZeroo/termforge/issues/38) 汇总原失败、未知原因和重开条件。相同失败再次出现时，保留新增端点并重开对应项。

最终开发包仍由 [#35](https://github.com/JavaZeroo/termforge/issues/35) 在声明配置复验。Vim 原 DLL 缩放与 Unicode／IME 的验收要求继续有效。

## 决策 8　双击表情选中该表情（2026-12-02）

在固定文本 `TF06|🙂|Z` 中，WindTerm 2.7.0 两轮均在双击 🙂 左半格时选中 `TF06|`，在双击右半格时选中 `|Z`。[原版鼠标坐标与逐次选文](https://github.com/JavaZeroo/termforge/blob/bfd32c89b162250f9ab57e90171beb394effc64b/research/ui/fixtures/2026-12-01-unicode-cells.json)

用户看到两种落点的原版结果后确认「双击表情本身就选中该表情，记录与 WindTerm 的差异」。在 TermForge 的上述场景中，双击任一半格均应只选中 U+1F642；高亮范围覆盖该表情，复制的 UTF-8 为 `f0 9f 99 82`，Windows 的 `CF_UNICODETEXT` 为 `d83d de42` 两个 UTF-16 码元及终止符。前缀、分隔符和后缀均在选区之外。其他表情（含多标量序列）按所点表情的实际边界验收，普通文字的词界继续依据原版调查。[文字与输入责任项 #30](https://github.com/JavaZeroo/termforge/issues/30)

## 决策 9　SGR 鼠标拖动保留实际按钮状态（2026-12-02）

用户确认「统一使用正确的拖动状态（推荐）。VT 应用收到标准 SGR，Win32 程序读到左键持续按下；记录与 WindTerm 的字节差异。」适用于本次核对的无修饰左键按下、跨格拖动、松开。Qt 从窗口事件取得网格位置及实际按钮状态，通过现有会话输入队列发送。固定 ConPTY 使用已有 VT 或 Win32 输入路径。仅在跟踪与 SGR 格式同时开启时上报。默认、关闭跟踪或仅启用旧格式时保留本地选择。旧格式跨越第 95 列或行的完整手势仍归 #28，包含按住时扩宽网格。

WindTerm 2.7.0 的两次实际前台会话均在已按下左键时从 (7,3) 移至 (10,3)，对端仍收到 `CSI <32;10;3m`，随后的松开为 `CSI <3;10;3m`。固定 ConPTY 读入原样字节时，Win32 记录的左键状态依次为 1、0、0。采用标准 SGR 后，Qt 发 `CSI <32;10;3M` 和 `CSI <0;10;3m`，Win32 依次得到 1、1、0。原 DLL 的 Vim 编辑中缩放合同仍归 #28。[原版系统鼠标两轮](https://github.com/JavaZeroo/termforge/actions/runs/46855213105/job/143369889532) · [同一实际 Qt 手势的 VT 与 Win32 对照](https://github.com/JavaZeroo/termforge/actions/runs/46856118243/job/143373000754) · [xterm SGR 格式](https://invisible-island.net/xterm/ctlseqs/ctlseqs.html#h3-Extended-coordinates)

## 决策 10　关闭会话取消未确认的拼音（2026-12-02）

原版固定微软拼音下，组合时点击存活的另一个标签，旧子进程会收到 `ni'hao`。直接点击原标签关闭符号并确认后，旧子进程收到 `nihao`。两种场景的接收文件和真实进程退出记录见[原版对照](../research/r155-original-switch-close.md)。

用户确认「关闭即取消未确认的拼音」，要求即将关闭的子进程为这次组合新增零字节；正常切换到另一个仍存活的标签继续沿用原版行为。取消从已接受的关闭请求生效。按下关闭按钮后移开释放会保留组合，关闭前已由空格确认的提交仍属于原目标。此决定适用于用户关闭标签和窗口时的组合输入；子进程自行结束后的候选窗按单独的原版观察记录。[#155](https://github.com/JavaZeroo/termforge/issues/155)

## 决策 11　键帽完整显示在自己的单元格内（2026-12-02）

用户在看到原版与 Windows 原生 Qt 的键帽对照后授权「目标是 符合用户直觉即可」。据此为 `0`–`9`、`#` 和 `*` 采用以下口径：单独追加 U+FE0F（VS16）时显示原有键面；追加 U+20E3 时，带或不带 VS16 的两种写法显示同一个完整键帽。每个键帽占一格，左右邻格保留各自的文字。

这个决定针对绘制。原始 UTF-8、光标列、鼠标选区和复制结果按输入的原始序列验收。其他带 VS16 的文字沿用各自的字体和布局。固定 WindTerm 会把键帽笔画画入左侧已有文字，正式产品在自己的单元格内完整呈现键面。[原版与 Windows 原生 Qt 的同位置对照](../research/r30-native-glyphs.md#键帽与左右分隔符)

## 决策 12　长组合标记保留原文并在上限处分片（2026-12-02）

用户确认「优先保留完整原文」。在固定 WindTerm 2.7.0 的两次独立会话里，`e` 后的 4096 个 U+0301 都留在一格，后缀位置未变。TermForge 应保留这一行为。达到有界存储上限后，剩余标记才可在后续显示格续排，记录超限次数；选区和剪贴板必须按原顺序返回全部标量。原版实际存储上限仍未知。宽格擦除另行核对。[固定原文和光标回复](../../research/ui/fixtures/2026-12-02-combining-erase.json) · [用户确认与执行项](https://github.com/JavaZeroo/termforge/issues/30)

## 决策 13　保留行首可见的组合标记（2026-12-12）

用户对 #30 的行首重音确认「如果是 bug 就修复。如果不是 bug 就跟随 WindTerm」。固定 WindTerm 2.7.0 直接写入 U+0301 和 X 后，公开正文、整行选文和拖选都只剩 X，查找原串也无法命中。先写入空格或 e 的两组对照均保留重音并可查找。据此将此处的原文丢失判为缺陷。[两轮六组独立会话](../../research/ui/fixtures/2026-12-12-isolated-mark.json) · [执行项](https://github.com/JavaZeroo/termforge/issues/30)

产品在第 1 列缺少底字时保留受支持的可见非间距标记。Qt 仅在排版时借用不换行空格，复制和查找使用原始标量。孤立重音占一格，后续 X 占第二格，光标停在第 3 列。Unicode 建议为这类缺少底字的标记提供显示底字，具体占列和光标是 TermForge 的实现决定。[Unicode §5.13](https://www.unicode.org/versions/Unicode17.0.0/core-spec/chapter-5/#G1095) · [适用范围与对照](../research/r30-edit-mark-attachment.md)

## 决策 14　宽字的单格覆写和擦除按指定列生效（2026-12-12）

在 `中|Z` 的第 2 列写 Q，再定位到第 3 列写 R，固定 WindTerm 2.7.0 两轮都显示 `QRZ`，R 位于第 2 列。用户确认「按指定列写入和擦除，清掉残缺宽字，保留其余列的位置，记录原版差异」。因此 TermForge 显示 `␠QRZ`，首格实际为空格，R 在第 3 列。只擦除一个半格时，原宽字和附着标记一起清除，右侧文字和样式不移动。ICH 和 DCH 涉及移动后续文字，另行核对。[原版和产品对照](../research/r30-wide-character-edits.md#擦除或覆写宽字的一半) · [执行项 #30](https://github.com/JavaZeroo/termforge/issues/30)

## 决策 15　补充变体选择符保留完整标量（2026-12-26）

用户在 #28 / #30 的本轮对齐工作中重申「除非windterm有bug，那可以倾向于修复」。沿用决策 13 对原文丢失的判断。固定 WindTerm 2.7.0 的两次独立整行选择中，U+E0100 至 U+E01EF 全部变成了 U+0100 至 U+01EF，公开行文本的结果相同。光标未多走一列，行内字符却被替换成了无关的字母。TermForge 保持该步进，屏幕、历史、查找和复制保留原始标量。此决定只涉及有底字的选择符，不为孤立的不可见选择符指定显示字形。[输入、行文本、整行选文和光标](../../research/ui/fixtures/2026-12-26-unicode-range-sweep.json) · [核对方法](../research/r30-selectors-and-tags.md)

## 实施边界

本节记录已定方向与实现边界；issue 的关闭不代表未验证能力已通过。数值性能容差仍受 AGENTS.md 和 ADR-0006 的单独确认要求约束。

| 决策 | 状态 | 证据 |
|---|---|---|
| 1 固定 ConPTY 为产品后端 | 产品入口（Qt）已使用；Win32 诊断 shell 仍为系统后端 | `CMakeLists.txt` 的 `termforge_qt_entry`、`cmake/ConptyBackend.cmake` |
| 2 2022 基线记录制 | **端到端生效** | `TERMFORGE_CONPTY_RECORD_HANDLES` 在探针与测试两侧生效；运行 41193269350 / 41193276156 的 `windows-2022-conpty` 均 success，artifact 仍记录句柄增长 |
| 3 回归型性能预算 | 规则已写入 `docs/research/r2-performance-budget.md` | 尚无受控基线，未启用为门禁 |
| 4 R2 单显示器范围 | 已同步到里程碑与 `docs/FEATURES.md` | `R2-local-terminal.md` 的 #31 行、`FEATURES.md` 的 DPI 行 |
| 5 交付 = 基础 + 已知差异清单 | 清单需随最终产物冻结 | #35 负责正式 Qt 包复建、声明能力复验与逐条差异；#29/#30 按用户要求继续保留 |
| 6 主屏 margin 原版缺陷修正 | 已登记用户确认 | 本 ADR 决策 6；原生 CHAR_INFO 差异不因此消除 |

**未随本 ADR 改变**：未被上述决定显式调整的验收合同、原版行为优先原则，以及性能数值需单独确认的要求。#31 的跨屏部分和 #35 的交付定位已经明确调整；其余未实现或未验证项须保留，不能因附了清单而自动视为通过。

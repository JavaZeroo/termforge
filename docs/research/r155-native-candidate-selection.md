# 固定微软拼音候选窗的物理命中与选词交付

在 Windows 11 x64 build 26300 的隔离会话，终端使用 Qt 6.10.3、固定微软拼音、96 DPI。组合期间，屏幕上的「1 你好」命中系统 TextInputHost 的窗口。实际点击首项后，拥有焦点的终端收到一次「你好」提交，独立子进程收到对应的六个 UTF-8 字节。此前只依据亮带、UIA 或 IMM 查询的候选归属现在有了原生窗口和实际选择的交叉证据。[两轮数据与构建身份](data/r155-candidate-selection.json) · [运行包构建](https://github.com/JavaZeroo/termforge/actions/runs/46653921139/job/142665134929)

## 同点命中

第一轮固定四个物理坐标，横坐标分别为 152、182、228、452，纵坐标均为 192。每一阶段先取得屏幕图，再调用 Windows 的物理坐标命中、MSAA 与窗口枚举接口。每轮运行前核对原生观察器、独立接收端、固定 ConPTY、Qt 和字体等 30 个文件。[采样代码](../../research/ui/ime_candidate_render_source.cs) · [WindowFromPhysicalPoint](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-windowfromphysicalpoint)

| 阶段 | 四点实际窗口 | MSAA 返回的窗口类型 |
|---|---|---|
| 输入拼音前 | 自有 Qt 窗口 | Qt 窗口 |
| 固定拼音正在组合 | 系统 TextInputHost 的 Windows.UI.Core.CoreWindow | ApplicationFrameWindow |
| Esc 取消之后 | 自有 Qt 窗口 | Qt 窗口 |

同一轮枚举出的全屏 TextInputHost 顶层窗口在三个阶段始终带有 DWM cloaked 标志值 2。原生物理命中在组合期间能定位另一个具有局部矩形的 CoreWindow。MSAA 在四个位置均未返回候选词名称。Qt 的 PrintWindow 裁剪区域在三个阶段均为单色，屏幕同一区域在组合时有 52 种 RGB 值。窗口归属采用实时命中与实际选词检验。[原生记录](data/r155-candidate-selection.json) · [MSAA 坐标查询](https://learn.microsoft.com/en-us/windows/win32/api/oleacc/nf-oleacc-accessibleobjectfrompoint)

## 首候选选择

第二轮使用同一产品和输入法。首次组合按 Esc 取消，再次键入 NIHAO。冻结坐标的首项合成图像人工读为「1 你好」，选择前将其 64×28 RGB 图案与第一轮的 SHA-256 逐字节比较。随后核对测试进程、前台、焦点、活动输入法、系统 TextInputHost 所属的 CoreWindow 和实际指针位置。两个鼠标事件均由系统接收。该轮通过鼠标左键确认首项。

| 96 DPI 的物理坐标 | 观测值 |
|---|---|
| 实际选择点 | (152,192) |
| 命中的 CoreWindow 和上层 ApplicationFrameWindow 的 GetWindowRect | 左 122、上 149、右 783、下 221，右下边界排除 |
| 穿过选择点、按同一窗口句柄逐像素扫描的横向命中区间 | [122,783)，纵坐标 192 |
| 穿过选择点的纵向命中区间 | [149,221)，横坐标 152 |

两个轴上的命中范围与窗口矩形吻合。固定光学亮带只占其中一部分。此次有效交付发生在原有 Qt 会话，Win32 的 owner 链没有指向 Qt 根窗口。TSF 枚举没有提供候选列表，输入法内部文档对象关系、矩形其余各点的逐像素命中及显示帧完成时间仍未知。[选择和接收记录](data/r155-candidate-selection.json)

组合前后保留两个普通 Ctrl+C 作为真实子进程对照。两轮各观察到 10 次 preedit 和一次「你好」提交。完整接收文件均为 `03 e4 bd a0 e5 a5 bd 03`，内外 Job 均自然退出 0、活动进程归零。第一轮通过空格确认，第二轮只通过首项点击确认。两轮分别留存源码、驱动、屏幕及接收文件的哈希。[输入法键路由对照](r155-native-ctrl-c.md) · [机器记录](data/r155-candidate-selection.json)

## 复验条件

在同配置项目隔离 VM 中，以对应构建的 `qt_native_ime_single_test --native-ime-single` 启动独立接收端和正式 Qt 控件。使用自有 Job 确认 GUI 线程、前台、焦点和固定输入法后，在组合前、组合中和取消后对同一主显示器捕获帧调用 `CandidateSource.Inspect`。二次组合时，仅在受审核首项 RGB 相同、物理命中实时满足条件时调用 `CandidateSource.SelectFirst`。核对完整接收文件、自然退出和 Job 终态。采样器可在 Windows PowerShell 5.1 中通过 `Add-Type -Path ime_candidate_render_source.cs -ReferencedAssemblies System.Drawing,Accessibility` 编译。原始截图和内部运行路径保存在隔离环境。

本次覆盖固定 Qt 构建的一次 96 DPI 单会话选词。原版字体操作、144 DPI、会话切换与隐藏的验收仍归相应合同。[#155](https://github.com/JavaZeroo/termforge/issues/155)

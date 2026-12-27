# 本地 Qt 构建依赖

正式 C++／Qt 构建固定使用 Qt **6.10.3** 的 Windows desktop **MSVC 2022 x64** `qtbase` SDK。应用动态链接 Core、Gui、Widgets，测试另使用 Test。此目录保存[归档清单](manifest.json)、[部署组件清单](components.json)和[许可文本](LICENSES/)；SDK 归档、运行库及插件由准备与部署工具取得。

## 来源与身份

manifest 固定了 Qt 官方 Updates.xml 和原始 qtbase 7z 的 URL、大小与哈希。官方包名为 `qt.qt6.6103.win64_msvc2022_64`，归档大小 **42,748,757 B**，SHA-256 为 `4db84dee7fe3c558f242bef0a88852613af76580dc6d2b24596479f47004dad7`；本次整理已重新核对本地原始归档及 Updates.xml。

对应源码为 [qtbase 6.10.3 源码归档](https://download.qt.io/archive/qt/6.10/6.10.3/submodules/qtbase-everywhere-src-6.10.3.tar.xz)及 Qt 官方仓库的 `v6.10.3`。本次为提取随包许可文本下载并测量了该源码归档：**50,509,856 B**，SHA-256 `383dc907816338f0cba72088a524c07458dfc69ce684ca9132fcc4fe91c24b0b`；归档本身不提交、不随产品分发。产品的完整对应源码交付条件仍属于分发审计，不因本记录完成。

最初本地准备使用 aqtinstall 3.3.0，会修补 qmake 和 `.prl` 的安装前缀。下面的自动复建直接解压同一官方归档，仅写相对的 `bin/qt.conf`（`Prefix=..`），保留原始 qmake 与 `.prl` 字节。**原始归档、两种准备方式得到的 SDK、最终部署目录是不同身份**，不能用归档哈希冒充 SDK 或产品目录的完整哈希；具体构建结果按各次证据绑定实际输入和输出。

## 本地构建

在 Windows x64、Python 3.12、CMake 3.31 和 Visual Studio 2022 C++ 工具环境中，可以使用已经完成的[固定 ConPTY 源构建](../conpty/README.md)准备 SDK 和本地运行时：

```powershell
python -m tools.prepare_qt_build --conpty-pair local/conpty-source-build/candidate-pair
```

命令把固定 Qt 和 [Microsoft CRT](../msvc_runtime/README.md) 官方输入存入忽略的 `local/qt-downloads/`，核对归档大小及 SHA-256，再生成新的 `local/qt-build-deps/qt/`、`local/qt-build-deps/conpty/` 和 `local/qt-build-deps/crt/`。它核对 Qt 构建／部署工具、四个模块、两个平台插件、SDK SBOM 和实际 qmake 版本。准备好的 ConPTY 文件对带有本次源构建的身份，CRT 安装包仅作归档读取并保留原许可与 NOTICE。

`--cache <directory>` 可以复用已取得的输入，`--offline` 要求所选官方归档和许可文档已经缓存。`--out <directory>` 应指向新目录。准备失败时保留已有缓存和 SDK，路径无关的结果记录在 `local/qt-build-preparation.json`。SDK 树哈希包含准备时写入相对配置的变化。

使用已核对的 Qt SDK 和[固定微软 ConPTY 文件对](../conpty/README.md)，只设置本次构建参数，无须修改全局 PATH：

```powershell
cmake -S . -B build/qt-cpp -G "Visual Studio 17 2022" -A x64 `
  -DTERMFORGE_BUILD_QT_SHELL=ON `
  -DTERMFORGE_BUILD_CANDIDATE_ADAPTER=OFF `
  -DBUILD_TESTING=ON `
  -DQt6_DIR="$PWD/local/qt-build-deps/qt/lib/cmake/Qt6" `
  -DTERMFORGE_CONPTY_BACKEND_DIR="$PWD/local/qt-build-deps/conpty" `
  -DTERMFORGE_MSVC_RUNTIME_DIR="$PWD/local/qt-build-deps/crt"
cmake --build build/qt-cpp --config Release --target termforge_qt_shell qt_cpp_shell_smoke qt_cpp_resize_smoke
python tools/msvc_runtime.py manifest --directory build/qt-cpp/qt-bin/Release --executable termforge_qt_shell.exe
python tools/msvc_runtime.py manifest --directory build/qt-cpp/qt-smoke-bin/Release --executable qt_cpp_shell_smoke.exe
python tools/msvc_runtime.py manifest --directory build/qt-cpp/qt-resize-bin/Release --executable qt_cpp_resize_smoke.exe
ctest --test-dir build/qt-cpp -C Release -R '^qt_cpp_(shell|resize)$' --no-tests=error --verbose
```

`Qt6_DIR` 应包含该版本的 `Qt6Config.cmake`；正式入口缺少或不匹配固定 ConPTY/CRT 时明确失败，不回退系统版本。CRT 按实际 VC Tools 目录版本检查兼容上限。最小 SDK 未安装翻译，当前构建使用 `windeployqt --no-translations --no-compiler-runtime` 部署 Qt，另显式复制固定 app-local CRT；Qt 默认 compiler-runtime 部署会携带待执行的安装包，不能代替这批便携目录的 DLL。完整运行时清单绑定最终目录，不代表所有许可和产品打包已验收。

上面的命令用于本地最小检查。专用 [Qt C++ CI](../../.github/workflows/qt-cpp.yml) 还从固定源码重建 ConPTY、校验 Qt 组件清单、核对产品暂存目录，并运行离屏回归、Windows QPA 剪贴板检查和真实子进程协议对照。CI 上传路径无关的准备与固定源码摘要、暂存清单、许可索引及运行时文件身份。完整覆盖和产物白名单以工作流为准。

CI 的 `windows-2025` 已实际解析到 `windows-2025-vs2026`，该映像没有 VS 2022 实例；因此工作流显式使用 [CMake 的 VS 2026 generator](https://cmake.org/cmake/help/latest/generator/Visual%20Studio%2018%202026.html)，要求 CMake 4.2 或更新。Qt SDK 仍是固定的 MSVC 2022 x64 包，不把 SDK 名称改称 VS 2026。[微软的二进制兼容说明](https://learn.microsoft.com/en-us/cpp/porting/binary-compat-2015-2017?view=msvc-170)允许较新链接器消费较早工具链构建的动态库，但实际兼容性仍由这次独立构建和会话检查证明；本地 VS 2022 验证与 hosted VS 2026 验证分别记录。

## 产品 staging 与部署边界

`windeployqt` 调用显式带 `--no-system-d3d-compiler --no-system-dxc-compiler`：系统 D3D 编译器与微软 DXC OOB 重分发文件既不在本仓库固定依赖中，也不是当前 Widgets 光栅入口静态链接的依赖，因此不从开发机 Windows SDK/System32 借用。`Qt6Core.dll` 静态导入的 `icuuc.dll` 由 Windows 11 System32 提供；构建目录中由 windeployqt 复制的副本只作为来源证据核对（必须与 System32 字节一致），staging 排除它而不随包分发。

[`packaging/qt-product/manifest.json`](../../packaging/qt-product/manifest.json) 冻结正式入口实际部署的 Qt 库/插件集合、OS 提供项、被排除的系统重分发文件与许可证据。`python -m tools.stage_qt_product stage` 只接受该清单、当前固定依赖准备摘要、固定 SDK 树哈希与逐文件字节都匹配的构建目录，输出路径无关的 `product-manifest.json`（含 source commit/tree、构建参数、入口、逐文件 SHA-256 和许可证据）；它会带入 [components.json](components.json) 冻结的部署组件清单、22 份规范许可文本、机器可读清单副本与 `QT-THIRD-PARTY-NOTICES.txt`。`verify` 子命令可重新核对已生成 staging 的文件集合与哈希。该 staging 仅用于工程验证。单独打包不会运行显示及替换测试。干净 Windows 11 运行、分发前审查和 R2 最终验收仍未完成。

## 部署组件与许可清单

[components.json](components.json) 由 `python -m tools.build_qt_component_inventory build` 从**同一固定 qtbase 6.10.3 源码归档**与 SDK 自带 SPDX SBOM 生成；`check` 子命令会重新解压固定归档、重算并逐字节比较已提交清单与许可文本，CI 每次运行该检查。证据分层如下：

- **已部署组件（42 个）**：仅当 SBOM 包关系把第三方包连到实际部署的 Qt 模块/插件包时才列入；每个组件还须与源码归档中的 `qt_attribution.json` 条目（Id、版本、许可 id、许可文件）交叉核对。清单记录部署文件、上游来源、归属文件成员与 SHA-256、上游许可文件与版权声明。
- **未部署声明**：源码树中存在但 SBOM 无对应包、归属模块未部署的声明分别列入 `declared_not_deployed`；仅通过内部构建/平台包可达的构建工具声明（如 extra-cmake-modules、KWin CMake 模块）列入 `excluded_attributions`，并标注理由。源码树中存在不等于部署二进制包含。
- **字节身份限制（实测）**：固定归档内 SBOM 的 packaged-file 校验只含 SHA-1 且**与归档内 SDK 二进制不匹配**；因此 SBOM 仅作为模块/组件关系证据，部署文件字节身份由固定归档 SHA-256、`prepare_qt_build` SDK 树哈希和 staging 逐字节核对承担。该限制记录在清单 `sbom.binary_file_checksums` 中。
- **许可文本**：22 个被引用许可 id 的规范文本从同一源码归档 `LICENSES/<id>.txt` 提取并随仓库提交（[LICENSES/](LICENSES/)）；组件原始的许可/版权文件身份记录在清单中而不重复提交。Qt 模块采用动态链接 LGPL-3.0-only 选项，其余备选许可文本不随包分发。
- **状态**：`materials_prepared_user_review_pending`。已核对固定 Qt 源码、重建和副本替换的限定场景。对应源码交付、替换条件及许可仍待分发前复核，干净 Windows 11 环境仍未验证。

## 将同一次构建转到 Windows 11 验证

手动运行 `qt-cpp.yml` 并勾选 `windows_verification` 时，CI 会从已核对的 staging 中取出项目文件、固定 ConPTY 文件对及许可材料，用构建目录中已部署的 Qt 和 CRT 试还原一次。单独的 `qt-cpp-windows-verification` 保留一天，内含不完整的 `local/windows-verification` 和分开存放的测试程序。它不含 Qt DLL、CRT、SDK 或完整可执行产品。日常推送不生成这份材料。

在测试机上，从同一运行的 `qt-cpp-product-staging` 取得 `qt-product-staging.json`。核实其提交与 GitHub Actions 显示的完整提交相同。准备一份本地运行目录，目录内 Qt、插件子目录、CRT 及许可文件的相对位置应与 `windeployqt` 和本项目 CRT 部署结果一致。可用已验证的旧运行目录提供相同字节，但入口程序和 ConPTY 始终取自本次构建。

```powershell
$s = Get-Content local/qt-product-staging.json -Raw | ConvertFrom-Json
python -m tools.qt_candidate_transfer restore --source local/windows-verification `
  --runtime local/verified-runtime --commit $s.source.commit `
  --manifest-sha256 $s.manifest_sha256 --out local/verified-product
if ($LASTEXITCODE -ne 0) { throw '还原失败' }
python -m tools.smoke_qt_archive local/verified-product
```

还原只写新目录。缺件或多件、开发覆盖、提交或清单不符、文件身份不符均会中止。核对还原后的 `staging` 与原运行摘要相同，再单独记录测试机、OS、显示、启动以及交互结果。测试程序的 `runtime-manifest.json` 来自同一运行的 `qt-cpp-runtime-manifests`，不得放进产品目录。

同一条还原命令也可把 `--runtime local/verified-runtime` 替换为 `--archives local/qt-downloads`。它只从本仓库清单指定的 Qt、CRT 及许可归档恢复缺件。缓存已经备齐时再加 `--offline`。还原不安装 Qt SDK，不运行 CRT 安装程序。

`windows_verification` 会在两台新的托管 Windows 运行器上独立还原，分别使用真实单屏 96 和 144 DPI。两次都要求 ZIP 摘要和两个观察器的身份与构建机相同。`tools.smoke_qt_archive --expected-archive-sha256` 会在启动前核对整包，随后检查进程实际加载的 app-local Qt 和 CRT、双标签、窗口交互、应用恢复、12 轮持续输出与回收。同时勾选 `qt_pinyin` 才会调用系统微软拼音。仅在一次性托管机调整显示比例和启用已有输入法。三个任务都不上传完整 ZIP。托管机自带开发工具。[同包验证](../../docs/research/r35-engineering-archive.md) · [两档实际 DPI](../../docs/research/r35-single-display.md)

## 对应源码与动态库替换验证

`third_party/qt/manifest.json` 把 `v6.10.3` 固定到 `7ddbc87d8e14ce51d2957ea72d0a6077593d5ff4`。`build_qt_component_inventory check` 核对源码归档长度、SHA-256、内部 `.tag` 和 `.cmake.conf`。与 13 份部署文件对应的 SDK SPDX 所属包必须逐个给出相同版本及提交。暂存时独立核对 SDK 清单指纹、逐包提交和随包清单，`THIRD-PARTY-NOTICES.txt` 包含源码 URL、提交和哈希。SBOM 记录的逐文件 SHA-1 差异仍保留。部署文件的实际字节身份以已固定的 SDK 归档、准备目录和成品清单为准。

在 Qt 工作流中勾选 `qt_source_replacement`，或在准备及暂存完成后的 Windows x64 VS 开发环境中运行以下命令。需要 Ninja、CMake 及同一份已验证的源码归档。测试程序和观察器在包外。可在网络不可用时使用缓存的原始归档。

```powershell
cmake --build build/qt-cpp --config Release --target qt_archive_grid
python -m tools.qt_source_replacement `
  --archive local/qt-downloads/qtbase-everywhere-src-6.10.3.tar.xz `
  --staging local/qt-product-staging `
  --grid-observer build/qt-cpp/bin/Release/qt_archive_grid.exe `
  --summary local/qt-source-replacement.json
```

脚本在独立目录从源码构建 Release 动态库。只替换临时副本清单中全部 Qt 运行文件，保持产品 EXE、ConPTY、CRT、字体和原始清单不变。检查替换文件均为不同的 x64 DLL，原清单的校验应拒绝该副本。实际运行仍从副本目录加载，分别核对窗口启动、两标签尺寸、文本及鼠标、自然退出和主动关闭。`qt_loaded_at_start` 仅列采样时确实从副本加载的 Qt 文件。其他插件功能、公开分发条件以及无开发环境机器须独立核对。工作流仅上传身份与观察记录，原始 SDK、重建库和产品副本均留在执行机。[已核对的文件哈希、实际加载与回收](../../docs/research/data/r35-qt-replacement.json)

## 许可与分发边界

Qt 模块保留自己的许可，不由项目 MIT 许可覆盖。[Qt 6.10 许可说明](https://doc.qt.io/qt-6.10/licensing.html)与 SDK SBOM／头文件显示，当前 Core、Gui、Widgets、Test 的模块许可选项包含 LGPL-3.0-only，以及相应 GPL／商业许可选项；manifest 保留精确 SPDX 表达式及实际 SBOM 身份。当前应用计划采用**动态链接的 LGPLv3 路径**，这不是对完整产品分发条件已经满足的声明。仓库随附从固定 qtbase 6.10.3 源码归档 `LICENSES/LGPL-3.0-only.txt` 提取的许可原文（[LICENSES/LGPL-3.0-only.txt](LICENSES/LGPL-3.0-only.txt)），staging 会把该文本连同其归档成员身份与 SHA-256 一起带入产品目录。

Qt 内还包含使用其他许可的第三方代码；不能仅凭模块级许可表达式代替实际部署文件清单。部署组件清单与规范许可文本已按固定 SBOM/源码归档整理，但产品分发前仍须完成对应源码与替换条件的核对，以及干净机器运行验证；当前记录只支持本地构建依赖、部署文件与许可材料的来源和身份。staging 的许可索引将该状态标为 `component_inventory_prepared_user_review_pending`，不将其写成已完成的再分发结论。

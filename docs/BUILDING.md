# 构建与 P1 验证

本文件记录 P1 工程的操作方法。目标产品是 Windows 11 原生 C++ 应用；当前可构建公共核心、诊断入口和显式启用的本地只读媒体探测、CPU顺序解码、有预算元数据索引、精确时间查找及带证明校验的独立定位模块。`acgv_bootstrap` 只提供版本与核心自检，尚不提供 Win32 GUI 或分析/导出工作流。

完整的 P1-T02 还需要 FFmpeg/OpenCV 依赖 smoke、实际 Windows 11 的 Debug/Release 构建及运行证据。构建脚本存在、主机单元测试通过或依赖版本已写入清单，都不能单独使该任务完成。任务和实际结果见 [ROADMAP.md](ROADMAP.md)、[PROGRESS.md](PROGRESS.md)。

## 1. 当前工程约定

| 项目 | 当前设置 |
|---|---|
| 语言 | C++20，禁用编译器语言扩展 |
| 本轮原生构建候选 | Windows x64、MSVC；实际 Windows 11 版本/SDK/工具链仍需记录验证 |
| 构建工具 | CMake ≥ 3.24、Ninja；实际使用版本由证据记录 |
| MSVC | `/W4 /WX /permissive- /utf-8 /EHsc`，Unicode 宏，Debug `/MDd`、Release `/MD` |
| 补充主机验证 | GCC/Clang 的显式 `portable-dev-*` 配置；不构成 Linux 产品支持声明 |
| 核心外部库 | 仅 C++ 标准库和平台线程库，无测试框架下载 |
| 媒体依赖 | 可选 `media-smoke` feature；见 [DEPENDENCIES.md](DEPENDENCIES.md) |
| GPU | 本增量无 GPU 调用或加速实现 |
| 产物 | `build/<preset>/`，由 Git 忽略 |
| 环境与原始验证输出 | `artifacts/`，由 Git 忽略；精简可共享记录放 `docs/evidence/` |

构建目录内生成 `build-manifest-Debug.txt` 或 `build-manifest-Release.txt`，记录编译器、CMake、目标系统、配置和依赖 smoke 开关。它不替代 Git 提交/工作区状态、真实运行日志或 Windows 11 环境报告。

## 2. Windows 11 环境盘点

在实际 Windows 11 x64 机器的 **x64 Native Tools/Developer PowerShell** 中进入仓库。需要 MSVC 的 C++ 桌面开发工具、Windows SDK、CMake、Ninja、Git。已有工具可直接使用；本工程不会自动安装或修改系统工具链。

```powershell
git status --short --branch
git rev-parse HEAD
powershell -NoProfile -File .\scripts\Get-Windows11Environment.ps1
```

环境脚本读取 Windows 客户端 `ProductType`、Windows 11 名称/构建号、版本、架构、CPU、内存、工作盘可用空间和工具版本，并写入带时间戳的 JSON。它不收集用户名、主机名、系统序列号或录像内容。脚本要求 Windows 11 客户端、x64 CPU/进程、可用 MSVC x64 开发环境和 CMake ≥ 3.24；环境条件检查失败返回退出码 `2`；输出冲突或执行错误返回非零退出码。已存在的指定证据文件不会被覆盖。可用 `-OutputPath` 指定新报告文件。

该脚本通过只说明环境盘点条件满足。应用启动、软件功能和 AT-N01 仍需单独验证。Windows Server CI、WSL、Linux 或交叉编译不能替代 Windows 11 运行验收。VM 应在共享证据中另行注明虚拟化、显示及 GPU 限制。

## 3. 无媒体依赖的 Debug / Release 构建

```powershell
cmake --list-presets
cmake --preset win11-x64-debug
cmake --build --preset win11-x64-debug
ctest --preset win11-x64-debug
.\build\win11-x64-debug\acgv_bootstrap.exe --version

cmake --preset win11-x64-release
cmake --build --preset win11-x64-release
ctest --preset win11-x64-release
.\build\win11-x64-release\acgv_bootstrap.exe --self-check
```

逐条检查退出码，前一条失败时先修复再继续；不得仅凭最后一条成功掩盖前面的失败。两个原生 preset 都构建 CPU 核心，且关闭 vcpkg manifest 安装和媒体 smoke。当前 CTest 注册 `core.contracts`、`core.time_difference` 与 `bootstrap.self_check`；实际检查数量以测试程序输出为准。`BUILD_TESTING=OFF` 可只构建库/诊断入口，但不能作为测试通过证据。

这些原生 preset 可用于 Windows 编译环境；名称中的 `win11` 表示目标要求，不是运行环境检测结果。环境证明应来自上一节的实际报告及运行记录。

## 4. 显式媒体库 smoke

先按 [DEPENDENCIES.md](DEPENDENCIES.md) 准备已指定提交的 vcpkg，并设置 `VCPKG_ROOT`。该步骤会下载并构建依赖；单独的媒体 preset 使用独立构建目录，保留无依赖核心构建的结果。

```powershell
cmake --preset win11-x64-media-debug
cmake --build --preset win11-x64-media-debug
ctest --preset win11-x64-media-debug

cmake --preset win11-x64-media-release
cmake --build --preset win11-x64-media-release
ctest --preset win11-x64-media-release
```

媒体 preset 打开 `ACGV_BUILD_DEPENDENCY_SMOKE` 与 `ACGV_BUILD_MEDIA`，启用 vcpkg `media-smoke` feature 和 `x64-windows` triplet，增加依赖 smoke、`acgv_media`、C API 合成夹具及九项媒体 CTest：`media.probe`、`media.decode`、`media.metadata`、`media.robustness`、`media.container_bounds`、`media.timeline`、`media.indexed_reader`、`media.frame_locator`、`media.locate`。加上三项核心/启动检查和依赖 smoke，完整配置共13项。只想使用 FFmpeg 媒体模块时可单独设置 `ACGV_BUILD_MEDIA=ON`、`ACGV_BUILD_DEPENDENCY_SMOKE=OFF`，不查找 OpenCV。库 smoke 与媒体集成仍需分别运行；原生 presets 尚待实际 Win11 验证。

## 5. 非 Windows 主机的补充开发检查

需要 C++20 编译器、CMake ≥ 3.24 和 Ninja。显式选择以下配置：

```sh
cmake --preset portable-dev-debug
cmake --build --preset portable-dev-debug
ctest --preset portable-dev-debug

cmake --preset portable-dev-release
cmake --build --preset portable-dev-release
ctest --preset portable-dev-release
```

非 Windows 主机未设置 `ACGV_PORTABLE_DEV=ON` 时配置会被拒绝。这些 preset 只验证跨平台公共代码、错误/时间契约和诊断入口；不能据此关闭 Windows 11 平台门禁。若显式打开媒体 smoke，非 Windows 开发检查使用实际安装的 OpenCV CMake package 和 FFmpeg pkg-config 包，并应单独记录宿主版本，不能作为 Windows vcpkg lock 的验证。

可选的 `scripts/verify_time_math.py` / `scripts/verify_time_difference.py` 配合 `tests/tools/` 内对应驱动提供独立任意精度数学核对；它们不在默认构建/CTest 中，产品无 Python 运行依赖。实际执行命令、固定种子和结果见 [首批证据 §5](evidence/2026-12-08-p1-bootstrap.md) 和 [精确时间差证据](evidence/2026-12-08-p1-time-difference.md)。

媒体模块可用 `portable-dev-media-debug/release`。在当前 Debian 13 宿主，先按 [DEPENDENCIES §5](DEPENDENCIES.md) 运行准备脚本、加载 `environment.sh`，再执行：

```sh
cmake --preset portable-dev-media-debug \
  -DOpenCV_DIR="$ACGV_HOST_DEPENDENCY_PREFIX/lib/x86_64-linux-gnu/cmake/opencv4"
cmake --build --preset portable-dev-media-debug --parallel 2
ctest --preset portable-dev-media-debug --verbose
```

Release 换用对应 preset。当前完整媒体配置为13项，包含新 `media.frame_locator` 和 `media.locate`；无媒体依赖的核心配置仍为3项。本定位检查点完整 Debug/Release 各13/13通过，ASan/UBSan为11/11（core两项、media九项，关闭bootstrap与依赖smoke），九条configure/build/ctest命令退出码均为0；51份源码/构建输入在最终验证前后保持一致。Sanitizer使用 `ASAN_OPTIONS=detect_leaks=0`，未做LeakSanitizer，宿主第三方共享库未重新插桩；完整命令与结果见 [定位证据](evidence/2026-12-08-p1-media-locate.md)。本检查点可解码媒体夹具均为临时 C API 合成文件，容器单元测试另用手工明确字节结构；原始录像不是测试输入。此前覆盖和限制保留在 [解码证据](evidence/2026-12-08-p1-media-decode.md)、[元数据证据](evidence/2026-12-08-p1-media-metadata.md)、[异常输入证据](evidence/2026-12-08-p1-media-robustness.md)、[索引/重放证据](evidence/2026-12-08-p1-media-indexed.md) 及 [测试说明](../tests/media/README.md)。

当前每次媒体打开会执行有界的容器声明/块头扫描；它读取头部并跳过不透明编码载荷，扫描成本随所检查元素数量增长。固定上限为1,048,576次头检查、1,048,576字节lacing头、4,096条轨道编号和64MiB重复Tracks比较位置（每位置读取两个副本）。超过任一上限返回ResourceExhausted。此为P1明确限制，尚未验证长录像打开耗时或设备自适应预算，不能从小夹具推导性能结论。

### 5.1 共同原点、索引与从头重放

已配置媒体构建后，可单独运行新增测试以定位问题；最终回归仍需执行完整 preset：

```sh
ctest --preset portable-dev-media-debug -R '^media\.(timeline|indexed_reader)$' --verbose
```

`TimelineOrigin` 从容器与全部普通音视频流的起点提示中选择最早精确候选，不依赖选定视频或导出音轨。它只返回 `Unknown` / `Provisional`，保存原始时间基与 O；相对时间调用精确差值运算后只舍入一次。改变原点必须使用同源、严格更高且与新元数据匹配的 timeline revision。

`FrameIndexStore` 每页256条固定元数据，默认页分配预算64MiB、记录上限1,000,000；实际容量取两个限制中先达到者。页预算包含页内记录容量、SHA-256证明、前序随机访问候选位置及链指针，实际单页大小由 `pageAllocationBytes()` 给出；不包含索引对象、单份源ID、分配器开销或调用方持有的像素，不是进程RSS上限。零预算允许建立空索引，首次需要记录时返回 `ResourceExhausted`；分配/校验失败不会提交新记录、证明/候选链或补写前一帧边界。原始PTS、生产者质量和format epoch保留；缺失、矛盾、重复或倒退时间另列异常。只有紧邻可靠帧的较晚起点能补齐前帧末边界，duration始终是hint，正常EOF不补造最终边界。

`IndexedVideoReader` 在索引接受后才返回帧，预算/取消/读取失败保持已接受前缀并进入相应终态。`replayFrame` 另开只读会话，从头逐帧核对接受过的FrameKey、format epoch和像素/格式证明，重放前后检查源快照；不改变顺序会话和已接受记录。整个对象及const查询/重放均采用单worker约定。元数据查询使用常量空间页定位hint支持前向访问；从头重放继续作为正确性基准，独立局部定位见下一节，长录像性能仍待验证。

本检查点集成的真实C API媒体覆盖重复PTS、负PTS和显式多视频选流。真实missing/reversed PTS、音视频首样本及priming/延迟/尾端夹具仍属于第二增量，不计入本次通过；此前对应异常契约的纯元数据证据保留。可信共同原点和可信最终时间仍未建立。

### 5.2 精确时间查找与独立局部定位

```sh
ctest --preset portable-dev-media-debug -R '^media\.(frame_locator|locate)$' --verbose
```

`frameAtOrAfter(index, rawMediaTime)` 只接受原始源时间，不自动应用 `Provisional` 原点。它要求索引已Complete、非空且全序列无时间戳异常，以精确有理数比较返回首个开始时间≥请求的FrameKey，不把请求先舍入到帧时基。早于首帧会返回首帧，这是ceil查找而非包含/最近帧命中；晚于最后帧开始时返回 `TimestampUnreliable`，因为duration hint不能确定最后帧的排除末时间。索引不完整或有异常同样拒绝时间映射；完整空索引和非法时基返回 `InvalidArgument`。查询顺序读取有预算的记录，不复制整个索引或保存结果数组，不承诺随机查询性能。

`locateFrame` 接受已被索引接受的完整FrameKey。只有Complete、全记录有像素证明、原始PTS可靠且严格有序、全部format epoch为1的索引可尝试局部定位；解码器key-frame标记仅提供候选入口。独立会话执行 `avformat_seek_file` 和codec flush，清理局部状态，输出帧的全局displayIndex保持unknown。首帧需精确对齐索引，后续逐帧匹配完整raw key、epoch及SHA-256后，才可为目标帧赋全局身份。SHA-256使用固定字节序/长度界定，涵盖BGR像素、尺寸/stride、SAR及像素/色彩来源；像素以1MiB块处理并检查取消。

默认 `maxRandomAccessFrames=512` 只限制局部尝试。关闭尝试、零尝试预算、不完整/异常索引、缺少可用候选、seek或对齐失败以及预算耗尽会重新打开会话从头回放；从头路径同样检查全部证明。取消和源冲突直接返回错误。回退可解码整个已接受目标前缀，512并非总解码量限制。`LocatedFrame` 明示方法、回退原因、尝试入口及成功产出的BGR帧数；该计数不包含探测内部工作和失败转换，不代表端到端加速测量。这是独立取帧，原顺序会话不改变，尚非有状态预览游标。

本次 `media.frame_locator` 八组181检查、`media.locate` 七组391检查在Debug/Release/ASan三配置一致通过。真实FFV1 CFR/VFR各6次在非零候选位置完成局部定位，MPEG4 B帧为5次局部定位、1次从头回放；输出像素与已接受身份一致。所有结果仅覆盖已声明的小夹具与宿主版本，详见[定位证据](evidence/2026-12-08-p1-media-locate.md)。

## 6. 记录与故障定位

每次共享验证至少记录：代码提交及工作区是否干净、OS/架构、编译器/SDK/CMake/Ninja 版本、preset、执行命令/退出码、CTest 的实际通过/失败/跳过数、原始日志位置及限制。Windows 11 必需运行证据缺失时，任务保持未完成，补充主机结果单列。

常见情况：`cl` 不存在时进入 MSVC x64 开发者终端；Windows 上 x86/ARM64 目标目前会被拒绝；`VCPKG_ROOT` 未设置只影响显式媒体 preset；媒体包找不到时不关闭 smoke 冒充通过。编译器警告默认视为错误，应先确认原因再改代码或设置；不得通过降低精度或测试门槛消除失败。

## 7. 实现参考

- [CMake presets 官方说明](https://cmake.org/cmake/help/latest/manual/cmake-presets.7.html)：共享 preset 与用户本地 preset 的边界。
- [CMake MSVC runtime 属性](https://cmake.org/cmake/help/latest/variable/CMAKE_MSVC_RUNTIME_LIBRARY.html)：`/MD`、`/MDd` 和 CMP0091。
- [Microsoft Win32_OperatingSystem](https://learn.microsoft.com/en-us/windows/win32/cimwin32prov/win32-operatingsystem)：环境报告字段。

上述来源说明 API/工具行为，不是本项目的实际构建或平台验收结果。

# 构建与工程验证

本文件记录 P1 媒体及 P2 配置与匹配工程的操作方法。目标产品是 Windows 11 原生 C++ 应用；当前可构建公共核心、诊断入口和显式启用的本地只读媒体探测、CPU顺序解码、有预算元数据索引、精确时间查找、带证明校验的独立定位、有限音视频起点证据、受限原点采用、显式视频末边界审计及全部普通音视频呈现时间审计模块。`acgv_bootstrap` 只提供版本与核心自检，尚不提供 Win32 GUI 或分析/导出工作流。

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

媒体 preset 打开 `ACGV_BUILD_DEPENDENCY_SMOKE`、`ACGV_BUILD_MEDIA` 和 `ACGV_BUILD_PROFILES`，启用vcpkg `media-smoke;profiles` features与 `x64-windows` triplet。当前默认包括3项core/bootstrap、1项dependency smoke、15项media、3项profile和4项vision测试，共26项。另开benchmark增加diagnostics与benchmark两项，共28项。只使用FFmpeg媒体模块时需同时设置 `ACGV_BUILD_DEPENDENCY_SMOKE=OFF` 和 `ACGV_BUILD_PROFILES=OFF`，此时不查找OpenCV/JSON/zlib。原生presets仍待实际Win11验证。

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
python3 scripts/prepare_profile_json_dependency.py
cmake --preset portable-dev-media-debug \
  -DOpenCV_DIR="$ACGV_HOST_DEPENDENCY_PREFIX/lib/x86_64-linux-gnu/cmake/opencv4"
cmake --build --preset portable-dev-media-debug --parallel 2
ctest --preset portable-dev-media-debug --verbose
```

Release换用对应preset。当前media/profile preset注册26项，开启benchmark为28项；core-only仍为3项。以下完整呈现审计的18项矩阵为当时历史检查点，不是当前测试数量。本轮完整呈现审计检查点Debug/Release各18/18通过，ASan/UBSan为16/16（core两项、media十四项，关闭bootstrap与依赖smoke），九条configure/build/ctest命令全部exit0；75份源码/构建输入前后SHA一致。新 `media.timeline_evidence` 十组346检查与全部既有项目在三配置通过，旧 `media.end_boundary` 自身也为十组346，二者是不同测试程序。完整记录见[呈现审计证据](evidence/2026-12-09-p1-timeline-evidence.md)。上一视频末边界增量完整Debug/Release各17/17通过，ASan/UBSan为15/15（core两项、media十三项，关闭bootstrap与依赖smoke），九条configure/build/ctest命令退出码均为0；69份源码/构建输入在最终验证前后保持一致。新增末边界十组346检查及其余既有测试均回归。Sanitizer使用 `ASAN_OPTIONS=detect_leaks=0`，未做LeakSanitizer，宿主第三方共享库未重新插桩；完整命令与结果见[视频末边界证据](evidence/2026-12-09-p1-video-end.md)。此前原点采用16/16、16/16、14/14见[历史证据](evidence/2026-12-08-p1-origin-adoption.md)，起点证据14/14、14/14、12/12及定位检查点13/13、13/13、11/11分别保留在[起点记录](evidence/2026-12-08-p1-media-start-evidence.md)和[定位记录](evidence/2026-12-08-p1-media-locate.md)。大部分可解码媒体夹具由C API生成，部分再按规范重组容器而保持编码/PCM载荷；原生时间夹具直接编写有限EBML/PCM，末边界夹具使用C API编码FFV1载荷再直接编写有限EBML。独立原始字段检查和C API解复用/解码验证作者真值。容器单元测试另用手工明确字节结构，原始录像不是测试输入；覆盖限制见[测试说明](../tests/media/README.md)。

当前每次媒体打开会执行有界的容器声明/块头扫描；它读取头部并跳过不透明编码载荷，扫描成本随所检查元素数量增长。固定上限为1,048,576次头检查、1,048,576字节lacing头、4,096条轨道编号和64MiB重复Tracks比较位置（每位置读取两个副本）。超过任一上限返回ResourceExhausted。此为P1明确限制，尚未验证长录像打开耗时或设备自适应预算，不能从小夹具推导性能结论。

### 5.1 共同原点、索引与从头重放

已配置媒体构建后，可单独运行新增测试以定位问题；最终回归仍需执行完整 preset：

```sh
ctest --preset portable-dev-media-debug -R '^media\.(timeline|indexed_reader)$' --verbose
```

`TimelineOrigin::fromMetadata` 从容器与全部普通音视频流的起点提示中选择最早精确候选，不依赖选定视频或导出音轨。该入口只返回 `Unknown` / `Provisional`，保存原始时间基与 O；相对时间调用精确差值运算后只舍入一次。元数据修订必须使用同源、严格更高且与新元数据匹配的 timeline revision。另一个受限入口可采用实际采集的首呈现参考，见 §5.4；它不把元数据提示升级为全局时间线证明。

`FrameIndexStore` 每页256条固定元数据，默认页分配预算64MiB、记录上限1,000,000；实际容量取两个限制中先达到者。页预算包含页内记录容量、SHA-256证明、前序随机访问候选位置及链指针，实际单页大小由 `pageAllocationBytes()` 给出；不包含索引对象、原点/原生快照绑定、分配器开销或调用方持有的像素，不是进程RSS上限。零预算允许建立空索引，首次需要记录时返回 `ResourceExhausted`；分配/校验失败不会提交新记录、证明/候选链或补写前一帧边界。原始PTS、生产者质量和format epoch保留；缺失、矛盾、重复或倒退时间另列异常。紧邻可靠帧的较晚起点可补齐前帧末边界，FFmpeg duration始终是hint，正常EOF不补造最终边界；最后一帧仅可由§5.5的独立原生审计通过后补写。

`IndexedVideoReader` 在索引接受后才返回帧，预算/取消/读取失败保持已接受前缀并进入相应终态。`replayFrame` 另开只读会话，从头逐帧核对接受过的FrameKey、format epoch和像素/格式证明，重放前后检查源快照；不改变顺序会话和已接受记录。整个对象及const查询/重放均采用单worker约定。元数据查询使用常量空间页定位hint支持前向访问；从头重放继续作为正确性基准，独立局部定位见下一节，长录像性能仍待验证。

本检查点的真实媒体覆盖重复/负 PTS、显式多视频选流，以及保持编码载荷的 missing/reversed PTS。后两种异常由独立 C API 解复用/CPU解码核对 original/best-effort PTS 与像素真值，再进入生产索引、精确查找及定位回退；并非把纯元数据测试当成实际媒体覆盖。有限首样本诊断见 §5.3，带原生资格检查的首呈现参考采用见 §5.4；受限全部普通音视频呈现审计见§5.6，视频最终时间的独立审计见§5.5。

### 5.2 精确时间查找与独立局部定位

```sh
ctest --preset portable-dev-media-debug -R '^media\.(frame_locator|locate)$' --verbose
```

`frameAtOrAfter(index, rawMediaTime)` 只接受原始源时间，不自动应用 `Provisional` 原点。它要求索引已Complete、非空且全序列无时间戳异常，以精确有理数比较返回首个开始时间≥请求的FrameKey，不把请求先舍入到帧时基。早于首帧会返回首帧，这是ceil查找而非包含/最近帧命中；晚于最后帧开始时仍返回 `TimestampUnreliable`，因为这个接口只返回真实帧；需要EOF边界时使用§5.5的 `boundaryAtOrAfter`，不能用duration hint补造。索引不完整或有异常同样拒绝时间映射；完整空索引和非法时基返回 `InvalidArgument`。查询顺序读取有预算的记录，不复制整个索引或保存结果数组，不承诺随机查询性能。

`locateFrame` 接受已被索引接受的完整FrameKey。只有Complete、全记录有像素证明、原始PTS可靠且严格有序、全部format epoch为1的索引可尝试局部定位；解码器key-frame标记仅提供候选入口。独立会话执行 `avformat_seek_file` 和codec flush，清理局部状态，输出帧的全局displayIndex保持unknown。首帧需精确对齐索引，后续逐帧匹配完整raw key、epoch及SHA-256后，才可为目标帧赋全局身份。SHA-256使用固定字节序/长度界定，涵盖BGR像素、尺寸/stride、SAR及像素/色彩来源；像素以1MiB块处理并检查取消。

默认 `maxRandomAccessFrames=512` 只限制局部尝试。关闭尝试、零尝试预算、不完整/异常索引、缺少可用候选、seek或对齐失败以及预算耗尽会重新打开会话从头回放；从头路径同样检查全部证明。取消和源冲突直接返回错误。回退可解码整个已接受目标前缀，512并非总解码量限制。`LocatedFrame` 明示方法、回退原因、尝试入口及成功产出的BGR帧数；该计数不包含探测内部工作和失败转换，不代表端到端加速测量。这是独立取帧，原顺序会话不改变，尚非有状态预览游标。

`media.frame_locator` 八组181检查、`media.locate` 九组491检查在本增量Debug/Release/ASan三配置一致通过。新增真实缺失/逆序 PTS 的完整扫描仍保留六帧和已接受的全局 FrameKey；时间查找返回 `TimestampUnreliable`，定位走带像素证明的从头回放。此前真实FFV1 CFR/VFR各6次在非零候选位置完成局部定位，MPEG4 B帧为5次局部定位、1次从头回放；这些小夹具结果保留在[定位证据](evidence/2026-12-08-p1-media-locate.md)，不推导长录像性能。

### 5.3 有限音视频起点证据

```sh
ctest --preset portable-dev-media-debug -R '^media\.(locate|start_evidence)$' --verbose
```

`collectStartEvidence(source, options)` 为全部普通音视频流分别打开原生只读会话，从头预读首个未丢弃的显示帧或音频样本；用户选择的视频不会缩小该集合，封面、字幕和附件不参加。各会话及最终报告核对同一原生文件身份、大小、mtime和源/revision。结果逐流标记 `Observed`、`EmptyAtEof`、`Unknown`、`Unsupported` 或 `BudgetExhausted`；只有全部普通流为前两种状态且至少一流有实际起点，才提供 `commonCandidate`。

当前验证范围为 FFV1/MPEG4 视频及 Matroska PCM_S16LE。音频启用 `SKIP_MANUAL`，保留未裁切帧的原始时间与样本偏移，不把同一 skip 处理两次。完整跳过的单帧块继续扫描，只有真实 demux EOF 和 decoder drain EOF 都成立才报告呈现为空。17/48000秒偏移与原始有理数时间精确合成；纳秒时基的真实夹具还验证先约去具体操作数中的公因子，保留原始 `1000000000 × 1/1000000000`，结果为 `48017/48000` 秒。无法在当前整数时间表示/策略内建立精确结果时保留操作数并返回逐流 `Unknown`。

Matroska `DiscardPadding` 作用于整个 Block；含 padding 的多个 laces 可能被 FFmpeg 重复附加 skip。预读核对相邻选中包的物理位置，不能证明独立 Block 或位置未知时保持 `Unknown`，不会据重复 skip 宣称空流或更晚起点。未验证的初始 padding、decoder delay、跨帧 skip 同样保持未知；其他编解码器和 MOV/MP4 音频 edit-list/priming 语义保持 `Unsupported`。此模块不承诺一般 CodecDelay、AAC/Opus priming 或音频播放/导出支持。

`StartEvidenceBudget` 默认最多32条普通流、4,096个显式循环读到的包、64MiB被接纳的压缩字节、1,024个解码帧；计数跨全部独立流扫描累计，并包括读到的其他流包。初始打开、容器检查及 `find_stream_info` 在这些计数之外。独立的 `maxDecodedFrameBytes` 默认256MiB，在 receive 后核对单个 AVFrame 的 `buf` / `extended_buf` 大小，与只限制返回 BGR 的 `ReaderOptions::maxFrameBytes` 分开；它不能阻止 FFmpeg 已发生的分配或约束内部缓存、全部 I/O、进程 RSS。耗尽工作预算会保留部分逐流证据并清空共同候选；取消、源变化和实际 IO/解码失败保持结构化错误。

这些可修改的报告是FFmpeg首次解码观察的诊断DTO，不修改既有 O、timeline revision 或索引，也不能直接用于采用原点。17样本运算只对FFmpeg已公开的操作数精确；原生 `DiscardPadding=354167ns` 在48kHz下并非整样本，却可被FFmpeg舍入成17。十二组1,156检查在本增量三配置一致回归，保留其观察范围；原生精度资格另由下一节检查。

### 5.4 原生时间资格与首呈现参考采用

```sh
ctest --preset portable-dev-media-debug -R '^media\.(origin_adoption|timing_policy)$' --verbose
```

| 接口 | 证据范围及作用 |
|---|---|
| `collectStartEvidence` | 保留公开诊断DTO，描述FFmpeg实际输出的首帧、样本及skip操作数 |
| `collectStartEvidenceSnapshot` | 运行真实采集，再检查原生Matroska时间声明；生成私有构造的只读 `CollectedStartEvidence` |
| `TimelineOrigin::revisedFromDecodedStarts` | 复核同一源/revision、原生快照及全部普通A/V流，逐流重算候选，返回严格更新revision的 `ObservedFirstPresentation` |
| `IndexedVideoReader::reopenWithDecodedOrigin` | 保留选定视频，准备独立reader和全新空索引；调用方成功后显式安装替代对象 |

只读句柄不能从公开DTO构造，复制/移动共享不可变记录；修改展示副本不改变采集事实。原点采用不信DTO摘要bool或预填共同候选，检查全部普通流必须已观察或真EOF呈现为空，且至少一流有可表示的首呈现时间。缺少原生快照的synthetic原点、不同文件/流集合、旧采集revision、相同或降低的新revision、取消及未解析流都会拒绝采用。来源快照在采用与重新打开的边界复核。即使O数值相同，新revision仍须严格增加。

原生资格检查要求本轮支持的有限Matroska声明范围、默认轨道时钟、零原始CodecDelay/TrackOffset/SeekPreRoll、精确整数PCM样本率及整样本DiscardPadding，并检查skip样本数可完整表示于FFmpeg的uint32字段。它以真正的TrackNumber对应样本率，排除被舍入或窄化隐藏的语义；非Matroska采用入口暂为 `Unsupported`，unknown-size范围、未知播放语义或不合格轨道保持未知。原有普通解码与诊断采集范围保留。

真实夹具分别验证CodecDelay为1ns/10000ns时，FFmpeg的初始padding和公开PTS可同时表现为零偏移；±1ns padding可变零样本；±354167ns可变17样本。新句柄均拒绝用于采用。±375000ns在48kHz下精确对应18样本，毫秒与纳秒时基均保留精确结果；leading skip使首样本为48018/48000秒，trailing skip不平移首样本。另用±268435456000000ns重现整样本数截断成零的压力输入；其padding大于Block，明确属于结构压力测试，不是合法priming支持证明。

额外原生扫描限制为1,048,576次头检查、64MiB实际读取字节（含重复头/声明比较）、4,096条轨道，跳过不透明编码载荷。预算耗尽清除采用资格，IO/取消/有限声明越界保持错误；成功、失败、取消及预算退出均恢复借用FILE位置，不改AVIO缓存。正式测试直接覆盖头预算耗尽和位置恢复，其他固定上限的存在不等于穷尽压力验证。此扫描与§5开头的普通容器检查、§5.3的预读工作计数分别计费，不代表总IO/RSS上限，也不验证载荷CRC或长录像性能。

新reader从显示索引0重新开始，以同一原始画面生成新revision的FrameKey；旧key在新reader中返回 `Conflict`。旧reader及其索引在替换成功或失败时都保持原状，显式保留的历史对象仍能作为历史会话使用；不存在全进程自动撤销。真实后续900ms帧早于采用的1000ms首帧参考，仍保留−100ms相对时间、逆序告警并拒绝可靠时间查找；绝对负播放时间在当前原生采用策略中保持未知。`ObservedFirstPresentation` 不等于全局最小时间、完整时间线审计或导出许可；这个入口本身不认证EOF尾端，视频末边界由§5.5独立审计。

原点采用八组86检查、原生时间资格八组276检查在Debug/Release/ASan三配置一致通过，既有起点证据与定位检查完整回归。该原点采用检查点的S04为 `IN_PROGRESS`；当前S04宿主工程结论及更强的完整呈现证据见§5.6。[历史证据](evidence/2026-12-08-p1-origin-adoption.md)保留其完整命令、输入快照与限制。

### 5.5 显式视频末边界和 ceil 边界查询

```sh
ctest --preset portable-dev-media-debug -R '^media\.end_boundary$' --verbose
```

普通 `readNext` 的真demux EOF和decoder drain只使索引Complete，不提升FFmpeg的duration提示。随后显式调用 `IndexedVideoReader::verifyEndOfMedia`，在新只读InputSession上检查同源/revision、原生身份/大小/mtime和普通A/V inventory，再按物理顺序把原生Block与完整解码索引逐条对应。

当前资格要求唯一普通FFV1视频、有限Matroska、合格原生轨道时钟、无lacing或引用依赖、严格递增的可靠original PTS、单一format epoch及全部帧像素/格式证明。原生Block数量、序号及精确起点必须一致；末Block必须显式保存正 `BlockDuration`，时长和相加结果受int64范围检查。早先显式duration跨越下一帧起点时拒绝认证，不解释重叠播放语义。`DefaultDuration`、`Info.Duration`、平均FPS及packet/frame duration均不能替代末Block声明。

成功通过私有提交同时写入最后record的 `endExclusive` 和 `verifiedVideoEnd`，保存原始TrackNumber、Block物理位置、末帧起点和显式时长；不改变共同原点、revision、已有FrameKey或EOF状态。返回DTO的SourceId等分配在提交前完成，失败不留下部分写入。源快照在native扫描前后与最终提交前复核，重复调用仍复验；取消、源变化和无法确认的时间不会清除已保存的历史元数据。公开 `EndOfMedia`/`VideoEndEvidence` 副本不能用于安装证据，新revision的新索引需重新完整解码和审计。

`boundaryAtOrAfter(index, rawMediaTime)` 在可靠完整索引上返回 `variant<FrameKey,EndOfMedia>`，保留原始有理数精度，不自动加减O。早于首帧按ceil返回首帧，等于最后帧起点仍返回该帧；`(lastFrameStart, verifiedEnd]`返回EOF标签，超过已验证尾端返回 `InvalidArgument`，不静默裁剪。未知尾端保持 `TimestampUnreliable`。EOF的index为one-past-last，不能当可解码FrameKey；这是元数据查询，消费保存边界时仍需复核源快照/revision，不是导出许可或有状态seek。

真实对照给出最后起点1200ms、显式duration75ms，确认视频排除末边界1275ms，区别于40ms默认提示推测的1240ms。缺失或零显式duration时，FFmpeg实际仍给出40ms正提示，生产审计拒绝；纳秒时基保留精确加法。lacing的115ticks被FFmpeg拆成57/58、uint64最大duration被观察为int64最大值、先前duration重叠、倒序/负播放时间，以及Timestamp置于Blocks之后而实际PTS全为0的推荐顺序偏离压力例均保留未知。

独立夹具Debug/Release各检查16个实际输入、96张完整画面、1,004项检查及917,280个像素字节；这是作者/直接C API证据，不是生产测试数量。另有21项原生结构探针，不能作为可解码视频或播放支持证据。生产 `media.end_boundary` 为十组346检查，在本轮Debug/Release/ASan三配置均通过。初次target构建只遇到新测试range-loop-construct警告，以 `const auto&` 修正，未关闭Werror；它不是旧生产源码红绿对比。源/测试范围与日志见[视频末边界证据](evidence/2026-12-09-p1-video-end.md)。

本轮临时工作目录重置后，从Git远端55127bc恢复，并在独立旧版本源码快照上跑Debug 16/16确认环境。18个固定开发包大小/SHA匹配；GCC14.2、CMake4.5.1、FFmpeg7.1.5、OpenCV4.10延续，实际Ninja为1.13.0.git.kitware.jobserver-pipe-1。当前会话的恢复环境可用下列命令加载；文件位于可重建的artifacts中，不是已提交工具链或Windows环境：

```sh
. artifacts/validation/host-restoration/environment.sh
```

末边界接口只认证选定视频。受限PCM全部有效样本的最大排除末时间由§5.6独立采集；一般priming/CodecDelay、其他容器/编解码器和Windows11运行仍需补证。任务状态由PROGRESS维护。

### 5.6 全部普通音视频呈现审计与共同最小原点

```sh
ctest --preset portable-dev-media-debug -R '^media\.timeline_evidence$' --verbose
```

`collectTimelineEvidenceSnapshot` 针对有限Matroska中的全部普通FFV1视频和unlaced PCM_S16LE音轨建立私有构造的只读 `CollectedTimelineEvidence`。采集先保存有预算的原生Block记录，再逐流独立从头解码；原生扫描回调不会通过AVIO重入借用的FILE。逐包核对物理位置、真实TrackNumber绑定、类型、载荷大小、精确原生PTS及skip信息，逐帧继续核对original/best-effort PTS、时基和一Block一帧关系。所有普通流均须达到真实demux EOF及decoder drain，全部原生Block都须有解码对应；选定视频或音轨不会缩小检查集合。

报告区分 `Complete`、`EmptyAtEof`、`Unknown`、`Unsupported` 和 `BudgetExhausted`。只有完整审计且至少一流有有效呈现才给出 `commonMinimum`，因此后续900ms帧/样本可把首呈现1000ms的候选修正为900ms。重复或逆序仍记录时间异常；得到最小值不代表时间线单调，也不授予可靠定位、视频尾端或导出资格。缺PTS、原生/解码时间矛盾、源变化及真实错误不会由FPS或其他提示补造成功。

PCM用原生精确整数DiscardPadding与decoder manual-skip字段交叉核对。有效样本区间为 `[rawPTS + leading/rate, rawPTS + (decodedSamples - trailing)/rate)`，两端精确运算；全部丢弃的Block不贡献起止点。报告的 `maximumAudioEnd` 是全部有效样本排除末时间的最大值，可能来自较早物理Block。可选显式BlockDuration必须等于完整解码样本时长（包含后来丢弃的样本）；96samples/48kHz对应2ms，1ms/3ms声明即使仍解出96samples也不能取得资格。非零CodecDelay/initial padding/preroll、lacing或未验证容器/codec语义保持未知或不支持。

`TimelineOrigin::revisedFromTimelineEvidence` 复核同源、原生快照、完整流集合及逐流最小操作数，以严格更高revision生成 `VerifiedPresentationMinimum` / `CompletePresentations` 原点。`IndexedVideoReader::reopenWithAuditedOrigin` 准备独立reader及空索引；调用方安装新对象后重建索引，旧key和旧尾证据不继承。历史对象保持原状，公开报告副本不能制造或改写采集证据。

默认最多32条普通流、1,000,000条原生Block记录、64MiB定长记录页；页预算包括页容量和链指针，不含分配器开销、报告字符串或FFmpeg内部内存。显式逐流扫描累计最多1,000,000个包、4GiB接纳的压缩字节及1,000,000个解码帧；跨流重复读取计入累计量。为区分刚好用满容量和真实EOF，可额外接收一个未接纳的包/帧后报告耗尽。单AVFrame在receive后检查256MiB缓冲限制。初始probe、原生扫描自己的头/字节预算另计，这些均不是总I/O或RSS上限。

独立新夹具保留六张完整FFV1图像和最多两条带样本标记的PCM轨，覆盖偏移、后续更早、重复、18样本前后丢弃、全丢弃、空轨、最大尾端不在最后物理Block、纳秒时基及显式PCM duration矛盾。Debug/Release独立工具各15个实际输入、198个解码帧、2,566项检查、859,950个BGR字节及10,368个PCM样本全部匹配，四条compile/run命令exit0；九份相关源码前后SHA一致。另用Python Fraction对两配置做136项精确值核对、0差异，均与生产CTest数量分列。新Timestamp后置BlockGroup压力例实际视频PTS为 `[0,75,150,225,300,0]`、两音轨均0；它不属于支持布局。原始记录和哈希见[独立夹具归档](evidence/logs/p1-timeline-evidence-fixture-archives.json)。

生产 `media.timeline_evidence` 为十组346检查，完整Debug/Release各18/18、ASan/UBSan16/16三配置通过，九条命令退出0，75份源码/构建输入保持一致；实际命令和限制见[呈现审计证据](evidence/2026-12-09-p1-timeline-evidence.md)。S04宿主工程子项已DONE，当前11/16工程子项DONE、5/16BLOCKED；父任务和Windows11平台门禁仍待真实原生证据。此结论保留已声明的显式Unsupported/Unknown范围，不等于广泛格式、音频播放、精确导出或完整软件验收。

### 5.7 基础媒体基准与性能遥测

在媒体 preset 的 configure 命令追加 `-DACGV_BUILD_BENCHMARK=ON`，即可构建 `acgv_bench probe-decode`。它复用生产探测/顺序CPU解码，输出每轮时间、CPU/RAM原始资源序列、输入SHA-256、构建census和失败记录。`BUILD_TESTING=ON` 同时提供五尺寸的本地C++合成生成器与相关CTest。原有不启用该选项的构建范围保留。

完整的Windows候选命令、可用宿主命令、默认一次预热/五次测量、200ms采样、独立验真和缺测/缓存/生命周期峰值口径见 [BENCHMARK.md](BENCHMARK.md)。原生Windows运行仍须按§2记录真实OS/MSVC/SDK，不能由Linux结果替代。

### 5.8 GameProfile与PNG资产

media presets现在一并启用profile。宿主在首次configure前按[DEPENDENCIES §6](DEPENDENCIES.md#6-gameprofile-json-与-png-预检2026-12-09)准备固定JSON头文件；可用 `-DACGV_JSON_INCLUDE_DIR=/absolute/include` 指向经验证的目录。需要已安装zlib开发包（当前宿主为1.3.1）；Windows由固定vcpkg清单解析。

```sh
python3 scripts/prepare_profile_json_dependency.py
cmake --preset portable-dev-media-debug -DACGV_BUILD_BENCHMARK=ON
cmake --build --preset portable-dev-media-debug --parallel 3
ctest --preset portable-dev-media-debug --verbose
```

诊断时可用 `ctest --preset portable-dev-media-debug -R '^profile\.' --verbose`，最终变更仍回归完整配置。三个测试为 `profile.json_document`、`profile.template_asset`、`profile.contracts`；使用本地合成无损PNG及明确负向输入，不需要真实游戏录像。所有检查在Release仍执行。

公开接口在 `include/acgv/profile/profile.hpp`：`parseGameProfile`/`serializeGameProfile`/`profileContentHash`负责有界严格schema及规范化；`freezeProfile`加载实际资产并取得独立只读快照；`copyProfile`/`reviseProfile`提供显式ID/revision与配置隔离。完整字段、缺省和来源格式见[PROFILE_SCHEMA](PROFILE_SCHEMA.md)。这一步不提供配置编辑GUI、磁盘原子保存或完整匹配流程。

固定a2ac6b1的最终完整Debug/Release各24/24、ASan/UBSan22/22通过，98输入前后不变；新增JSON7组含256混合树、asset10组1143、profile12组1083。实际命令、失败修复及平台限制见[本轮证据](evidence/2026-12-09-p2-profile.md)。

### 5.9 几何、采样与 CPU 匹配

媒体 preset 随 `ACGV_BUILD_PROFILES=ON` 构建 `acgv::vision` 和四项测试。按上一节准备环境并构建后，可用 `ctest --preset portable-dev-media-debug -R '^vision[.]' --verbose` 单独诊断。完整回归使用[三配置命令](evidence/2026-12-15-p2-sampling.md)。

`vision.geometry` 检查源栅格、有效区域、ROI、尺度和 GUI 仿射坐标。`vision.sampling` 在测试临时目录生成 PNG 和 FFV1/MKV，核对解码后的帧身份、原生与降采样像素、候选位置、取消及内存预算。测试需要 FFV1 编解码、Matroska 读写和可写临时目录。无需外部游戏录像。原生 Win11 仍按 §2、§4 另行验证。

`vision.matcher` 用三种归一化方法验证单模板多尺度、多通道与灰度、分母有效性、命中阈值和源框。可单独运行 `ctest --preset portable-dev-media-debug -R '^vision[.]matcher$' --verbose`，详见[匹配验证](evidence/2026-12-15-p2-cpu.md)。

`vision.trial` 在三个非等间隔 FFV1 帧上检查多模板顺序、同帧冲突、逐模板错误和试用隔离。入口见 [frame_matcher.hpp](../include/acgv/vision/frame_matcher.hpp)，复现见[试匹配证据](evidence/2026-12-15-p2-trial.md)。

- 正式分析通过 `freezeProfile` 获取快照，逐帧调用 `matchFrame`。读取每条 `TemplateOutcome::status()` 后再取结果。Failed 需保留错误及原模板索引，InvalidCandidate 没有有效分数，两者都不能作为 Miss。
- 编辑器通过 `freezeTrialProfile` 固定当前草稿，向 `matchTrial` 传入同一时间线的一帧或多帧。默认最多 128 帧及 1,024 条启用模板结果，可通过 `TrialLimits` 调整。试用不修改配置、revision 或已返回的正式结果。界面接入归 P5。

## 6. 记录与故障定位

每次共享验证至少记录：代码提交及工作区是否干净、OS/架构、编译器/SDK/CMake/Ninja 版本、preset、执行命令/退出码、CTest 的实际通过/失败/跳过数、原始日志位置及限制。Windows 11 必需运行证据缺失时，任务保持未完成，补充主机结果单列。

常见情况：`cl` 不存在时进入 MSVC x64 开发者终端；Windows 上 x86/ARM64 目标目前会被拒绝；`VCPKG_ROOT` 未设置只影响显式媒体 preset；媒体包找不到时不关闭 smoke 冒充通过。编译器警告默认视为错误，应先确认原因再改代码或设置；不得通过降低精度或测试门槛消除失败。

## 7. 实现参考

- [CMake presets 官方说明](https://cmake.org/cmake/help/latest/manual/cmake-presets.7.html)：共享 preset 与用户本地 preset 的边界。
- [CMake MSVC runtime 属性](https://cmake.org/cmake/help/latest/variable/CMAKE_MSVC_RUNTIME_LIBRARY.html)：`/MD`、`/MDd` 和 CMP0091。
- [Microsoft Win32_OperatingSystem](https://learn.microsoft.com/en-us/windows/win32/cimwin32prov/win32-operatingsystem)：环境报告字段。

上述来源说明 API/工具行为，不是本项目的实际构建或平台验收结果。

# auto-cut-game-video

基于用户自定义图像模板的游戏录像自动剪辑程序（必须在 Windows 11 正常运行的原生桌面应用）。

用户从已有录像截取开局和结局画面并框选 ROI，程序通过 OpenCV 模板匹配定位模式出现的时间与显示帧，经事件确认、去重和对局配对后，在时间轴上提供人工复核，并使用 FFmpeg C API 将每局游戏分别导出为独立视频。

## 文档

| 文档 | 内容 |
|---|---|
| [需求分析](docs/REQUIREMENTS.md) | DEC-01～DEC-15、FR/NFR、开放项、统一需求追踪矩阵及逐项自测用例 |
| [概要设计](docs/DESIGN.md) | 系统架构、接口契约、模板匹配、时序、视频及多流策略、GUI、配置迁移、测试与部署路线 |
| [详细设计](docs/DETAILED_DESIGN.md) | C++ 模块与接口、数据结构、算法与伪代码、FFmpeg 导出、多音轨同步、GUI、并发、存储、详细自测设计 |
| [分辨率兼容与性能专项测试方案](docs/PERFORMANCE_TEST_PLAN.md) | 录像尺寸、画幅、屏幕/DPI、CPU/GPU/RAM/VRAM 测量、质量门禁、BALANCED 选型及分阶段基准 |
| [代码实现路线图 ROADMAP.md](docs/ROADMAP.md) | P0～P8 的 AI Agent 任务分解、依赖、完成条件、阶段门及执行/交接规则 |
| [项目进度 PROGRESS.md](docs/PROGRESS.md) | 唯一实施任务状态台账、证据引用、当前任务、人类决策和交接记录 |
| [构建与验证](docs/BUILDING.md) | Windows 11 环境盘点、Debug/Release presets、补充宿主测试命令 |
| [媒体基准与性能遥测](docs/BENCHMARK.md) | probe-decode 命令、五尺寸合成输入、原始采样、统计口径及缺测说明 |
| [GameProfile schema](docs/PROFILE_SCHEMA.md) | 配置字段/缺省、精确来源、PNG支持范围、不可变快照与内容hash |
| [依赖清单](docs/DEPENDENCIES.md) | 固定 vcpkg 基线、CPU 媒体库 features 及依赖 smoke 范围 |

## 技术路线

- C++、Win32：Windows 11 原生桌面程序（强制平台）；首选 x64 工程基线，具体版本/构建号及架构支持待实测，未承诺其他平台。
- OpenCV：用户自定义模板、图像预处理和模板匹配；不使用 YOLO 或其他深度学习识别模型。
- FFmpeg C API：视频解码、显示时间戳、精确定位、快速流复制和精确重新编码；不调用 ffmpeg.exe 执行核心业务。
- CPU 基线及可选 GPU 加速；默认 BALANCED（资源占用与处理速度平衡），解码/匹配/编码后端独立选择；建议 CMake、MSVC、vcpkg。
- 广泛分辨率兼容：不设置固定分辨率白名单，源录像、空间分析、GUI 预览及输出分辨率解耦；默认保留源显示尺寸与质量约束，实际支持范围待专项测试。

支持多游戏配置、逐帧与粗细两阶段检测、批量处理、时间轴编辑、不完整对局复核、每局独立输出。

## 项目进度

**四份文档已按用户指令冻结为 DF-01-2026-12-08：需求分析 v0.5、概要设计 v0.5、详细设计 v0.4、性能测试计划 v0.3。代码实现已获授权，已推进到 P2 的 CPU 多模板与试匹配服务；路线图及进度台账现位于 docs/。**

DEC-13/14 登记广泛分辨率兼容和默认 BALANCED，DEC-15 登记 Windows 11 必需运行平台；DF-01 已登记为 FROZEN（见详细设计 §16.1），与业务 DEC/OP 独立；冻结不代表待验证参数或软件验收通过。专项方案定义 18 种候选录像尺寸、GUI/DPI 场景及 PT-01～PT-11；其 §4.3 提供 R/G/S→PT→AT 覆盖导航。这些是计划，不是实测支持声明或性能数据。复审请从本页文档索引打开完整 Markdown（GitHub Raw 可获取全文），勿以聊天预览或截断片段替代原文件。

文档覆盖 15 项 DEC、26 项有效 FR（FR-15 保留为撤销项）及 17 项 NFR。实施计划含 43 项稳定父任务（P1～P8 为 40 项实现/验证任务）；实际任务进度以 PROGRESS 为准，任务定义以 ROADMAP 为准。统一追踪和验收清单位于需求文档 §12；8 项开放问题及阻塞阶段位于 §11。首个工程增量已建立 C++20 core、诊断入口、单元测试、CMake presets 及 Windows 11 环境采集脚本。实际构建与测试结果见 [PROGRESS.md](docs/PROGRESS.md)，软件全项验收仍以需求 §12 为准。目标游戏及真实录像尚未指定，识别阈值、边界语义、准确率和加速性能均需验证。初始媒体依赖清单已固定，实际 Win11 依赖构建、项目许可证及分发验证尚待完成。

当前处于首批代码实现阶段，尚无经过完整 Windows 11 验收的可发布应用；已有受限合成probe/decode实测，真实游戏、完整兼容性和质量/性能验收仍待完成。

## 首批代码

新增 `acgv::profile`：严格JSON与schema v1、精确来源元数据、canonical内容hash、相对PNG资产/IDAT展开校验和规范化不可变配置快照；支持合法草稿、显式revision修订及复制隔离。P2-T01-S01/S02宿主子项已完成：固定a2ac6b1的Debug/Release24/24、ASan/UBSan22/22通过，98源码输入不变；JSON7组含256混合树、asset10组1143、profile12组1083检查通过。字段见[PROFILE_SCHEMA](docs/PROFILE_SCHEMA.md)，[完整证据](docs/evidence/2026-12-09-p2-profile.md)记录支持范围。

新增 `acgv::vision` 的几何与采样接口。以真实 BGR 帧及不可变配置快照为输入，保留源 FrameKey 和 PTS，按阶段计算搜索区域、模板尺度和映射后的源框。固定 c874a6d 的 Debug、Release、ASan/UBSan 各通过 26/26 项，含 4K 与奇数尺寸的合成视频。详见[坐标和采样证据](docs/evidence/2026-12-15-p2-sampling.md)。

`OpenCvTemplateMatcher` 支持单模板多尺度匹配，按方法判定有效候选，并保留得分、阈值、尺度、源框和诊断。固定 1b9b61d 的三配置各通过 27/27 项，见[匹配验证](docs/evidence/2026-12-15-p2-cpu.md)。

`matchFrame` 按配置顺序返回各启用模板的证据，同一帧可同时保留开局和结局命中。`matchTrial` 在当前帧或短区间试用配置草稿，沿用同一 CPU 算法，试用不改动正式结果。固定 6628be6 的 Debug、Release、ASan/UBSan 均通过 28/28 项，详见[调用方法](docs/BUILDING.md#59-几何采样与-cpu-匹配)和[试匹配验证](docs/evidence/2026-12-15-p2-trial.md)。

新增 `acgv_bench probe-decode` 基准入口、进程CPU/RAM原始采样、绑定原生只读文件快照的SHA-256以及五尺寸合成生成器；用法与度量边界见 [BENCHMARK.md](docs/BENCHMARK.md)。P1-T06-S01宿主子项已完成：Debug/Release21/21、ASan/UBSan19/19，五尺寸Release各1+5次、65份原始结果及11,590项独立检查通过；[当前基准证据](docs/evidence/2026-12-09-p1-probe-decode.md)保留全部实际口径和限制。真实Win11独立待补。

- `acgv_core`：带类型的稳定 ID、错误与 Result、受检整数运算、精确有理数时间比较/换算、半开帧区间、可选 PTS/帧身份、取消与 RAII。
- `acgv_bootstrap --version / --self-check`：只验证工程启动与真实 core API；尚未实现最终 Win32 GUI 或视频工作流。
- `acgv_core_tests`：六组独立运行期检查，Release 中仍有效；无媒体依赖的核心配置包含 `core.contracts`、`core.time_difference` 和 `bootstrap.self_check` 三项 CTest。
- `subtractTimestamps`：跨时基完整差值只舍入一次，极值先抵消、最终范围检查；无浮点或编译器专用128位整数依赖。新单测6组858检查，Debug/Release独立Fraction oracle各107,333项/0差异，原72,000项时间oracle回归通过。
- `acgv_dependency_smoke`：实际通过 FFmpeg 五库链接、头文件/运行库版本核对、CPU OpenCV 模板定位与 PNG 无损往返；提供固定宿主开发包准备脚本和构建信息记录。
- `acgv_media` / `probeMedia`：通过只读 custom AVIO 探测本地 MP4/MKV 的基础流信息、保留原始时间基/可选时间戳、验证显式选流，拒绝外部资源；C API 合成媒体的三组探测测试已通过。
- `SequentialVideoReader`：CPU 顺序解码、原始/best-effort PTS、真实显示索引、独立BGR8帧、真实EOF与取消/错误区分；CFR/VFR/B帧、奇数尺寸、SAR、色彩负向、色度位置与输入变更共九组640检查通过。
- 媒体元数据：保留容器/流原始标签、codec/pixel/color 信息、声道布局及未知状态、原始显示矩阵、文件身份/时间；稳定选择普通视频流并排除封面。六流 MKV、PNG 封面 MP4、旋转及元数据预算共五组396检查通过。
- 异常输入与资源边界：修复精确BGR预算误拒、有限容器截断和损坏MKV块头被误当作正常EOF的问题；容器结构检查有明确预算、取消及覆盖诊断。合法unknown-size输入与相同重复Tracks保持可用；五组342项真实媒体回归、十组9,256项结构检查通过。
- `TimelineOrigin` / `FrameIndexStore`：元数据起点提示只产生 `Provisional` 或 `Unknown`；有限首呈现证据可采用 `ObservedFirstPresentation` 参考，完整呈现审计可采用下述 `VerifiedPresentationMinimum`，两者均要求严格更新 revision。索引按固定页存放元数据，保留原始时间戳、生产者质量和格式 epoch，显式记录重复/缺失/逆序，按相邻可靠帧起点补半开末边界；普通EOF仍不补造尾端，另由显式原生审计确认受支持的最终边界。既有索引契约八组147检查通过。
- `IndexedVideoReader`：顺序解码与有预算索引集成；按已接受的 `FrameKey` 在独立会话中从头重放，逐帧核对原始身份、格式 epoch 及 SHA-256 像素/格式证明，并复核源快照。CFR/VFR/B帧、重复/负 PTS、显式多流、预算、取消和冲突共十组755检查通过。
- `frameAtOrAfter`：在完整且全序列无时间戳异常的索引上，精确比较原始有理数时间，返回首个起点不早于请求的帧；不先换算舍入，不应用暂定原点。早于首帧时按 ceil 语义返回首帧，晚于最后帧起点时返回 `TimestampUnreliable`，因为该接口只返回帧；包含已验证EOF的边界查询另见下述 `boundaryAtOrAfter`。八组181检查通过。
- `locateFrame`：为具备完整证明、可靠原始 PTS 和单一格式 epoch 的索引尝试独立局部 seek，flush 后逐帧核对原始身份与像素/格式证明，再赋予全局显示索引；不满足条件、对齐失败或超出局部尝试预算时重新从头回放。取消和源冲突保留错误。此前真实 FFV1 CFR/VFR 各6次通过非零候选位置的局部定位，MPEG4 B帧为5次局部定位、1次从头回放；本增量加入下面两种真实异常，定位测试扩为九组491检查。
- 真实缺失/逆序 PTS：完整 FFV1/MKV 夹具分别保留真实缺失的 original/best-effort PTS 和 `1040→1020` ms 逆序，编码载荷及独立像素真值不变。生产索引保留六张画面与时间异常，拒绝不可靠的时间查找，按已接受的全局 `FrameKey` 从头回放并验证像素；不会用平均 FPS、显示索引或其他时间戳补造可靠时间。
- `collectStartEvidence`：为全部普通音视频流独立从头有限预读，保留首个未丢弃帧/样本的原始时间和精确样本偏移。当前支持 FFV1/MPEG4 视频及受限 Matroska PCM_S16LE；17个样本偏移和纳秒时基真实夹具验证不先按毫秒舍入。含 padding 的 laced Block、未知物理位置、未验证的初始 padding/跨帧 skip 保持 `Unknown`，其他音频编解码器及 MOV/MP4 音频语义保持 `Unsupported`。十二组1,156检查覆盖空流、全流候选、预算及失败；只有所有普通流均已观察或真 EOF 为空，且至少一流有有效起点，才返回共同候选。
- `collectStartEvidenceSnapshot` / `CollectedStartEvidence`：调用真实采集流程，再检查原生 Matroska 时间声明，返回私有构造的只读证据句柄。公开诊断 DTO 无法构造该句柄，修改其展示副本不改变采集事实。原生检查覆盖有限声明、真实 TrackNumber 对应的样本率、零 CodecDelay/默认轨道时钟、整样本 DiscardPadding 及32位 skip字段范围；未知范围或未支持语义保留 `Unknown` / `Unsupported`，不能用于采用原点。
- `revisedFromDecodedStarts` / `reopenWithDecodedOrigin`：核对同一原生文件快照及全部普通音视频流，逐流重算首呈现候选，并要求严格更新 timeline revision。重新打开生成独立 reader 和全新空索引，旧 `FrameKey` 在新 reader 中被拒绝；原 reader 保持原位置和版本，调用方显式安装替代对象。新状态仅表示采用了解码首呈现参考，不授予全局时间线、尾边界或导出资格。

- `verifyEndOfMedia`：真实demux EOF和decoder drain后，独立审计同一源快照的有限Matroska。当前仅接受唯一普通FFV1视频、无lacing/引用依赖的Block、完整可靠original PTS、单一format epoch及全部帧证明；逐Block序号、数量和精确起点必须与索引一致，最后Block必须有显式正 `BlockDuration`，早先显式duration不得跨越下一帧起点。成功通过私有事务补写最后record的排除末时间并保存原生证据；失败保留已有历史元数据。
- `boundaryAtOrAfter`：在精确ceil查询中返回真实 `FrameKey` 或带源/流/revision/计数的 `EndOfMedia`；`(lastStart, verifiedEnd]` 映射EOF，超过已验证尾端明确拒绝，不静默裁剪。公开DTO不能用于安装证据；实际消费边界仍须复核源快照。新revision需重新完整解码和审计。
- `collectTimelineEvidenceSnapshot` / `CollectedTimelineEvidence`：为全部普通A/V流完整从头解码至真实demux EOF和decoder drain，原生Block、压缩包和解码帧逐项核对。当前支持有限Matroska中的FFV1视频和unlaced PCM S16LE音频；按实际包位置绑定TrackNumber，核对原始时刻、载荷大小和精确skip，不按stream index猜测轨号。全部流完整且至少存在一个有效呈现时，才给出全源最小呈现时间；部分结果、预算耗尽、不支持或未知语义保持可查看且无共同minimum。
- PCM完整样本区间：保留raw PTS、样本offset/rate和原生Block位置，精确计算leading/trailing丢弃后的有效起止；全丢弃Block不贡献起点/尾端，空流必须真EOF。每流最大有效排除末时刻可来自较早的物理Block。若声明 `BlockDuration`，它必须等于包含padding在内的完整解码样本时长；96samples/48kHz的2ms正例与1/3ms冲突反例分开验证。`audioIntervalsNotOrdered` 表示未满足“按时间顺序、互不相交”的区间条件，不能单独解释成实际重叠。
- `revisedFromTimelineEvidence` / `reopenWithAuditedOrigin`：只接受真实不可伪造的完整审计句柄，重新核对文件快照、全流集合、raw时间及精确样本操作数，以严格新revision采用 `VerifiedPresentationMinimum` / `CompletePresentations`，重新创建独立reader和空索引。该状态只证明支持范围内全部有效呈现的最小值；重复/逆序告警、视频尾端审计和导出条件继续独立判断。修改公开报告副本不能修改证据，旧FrameKey不能进入新索引。

上一完整呈现审计检查点，完整媒体配置Debug/Release各18/18项CTest通过；ASan/UBSan通过16/16项（core两项、media十四项，关闭bootstrap与依赖smoke）。九条configure/build/ctest命令均退出0，75份源码/构建输入前后一致；新增 `media.timeline_evidence` 十组346检查及全部既有测试在三配置通过。此前 `media.end_boundary` 也是十组346，二者为不同测试套件。LeakSanitizer关闭未验证，宿主第三方共享库未重新插桩；视频末边界17/17、17/17、15/15及更早结果保留为历史证据。

P1-T05-S04与P1-T06-S01已完成各自宿主工程合同，证据范围分别见完整呈现审计与probe-decode基准记录。P1的18个工程子项为12 DONE、6 BLOCKED；P2-T01～T03 各有两个宿主子项完成、一个 Windows 11 子项待验证。下一项是 P2-T04 工作区复用、等价分块与 CPU 微基准，细分及状态见[ROADMAP](docs/ROADMAP.md)与[PROGRESS](docs/PROGRESS.md)。真实Windows11条件仍独立阻塞，43项稳定父任务口径不变；更广codec、匹配和导出验收继续按后续任务补齐。

实际测试环境为 Linux/GCC。既有 `collectStartEvidence` 保留 FFmpeg 解码观察的诊断用途，精确样本运算不会恢复解复用时已丢失的原生精度：真实 CodecDelay 1ns/10000ns 可被量化成零，±1ns padding可变成零样本，±354167ns可变成17样本。新只读句柄的资格检查拒绝这些采用请求；±375000ns在48kHz下精确对应18样本，属于受限正例。超大整数 padding 的32位截断压力输入单独标为不受支持的结构测试，不作为合法 priming 支持声明。

`ObservedFirstPresentation` 仍不证明全局最小时刻：真实后续900ms帧可以早于所采用的1000ms首帧参考，保留其−100ms相对时间及逆序告警。完整审计可以另行取得900ms的真实minimum，但不把重复/逆序变为可靠单调索引，也不自动生成视频尾端。绝对负播放时间、复杂priming和非零原生CodecDelay等未验证语义保持未知；普通解码继续保留raw PTS。缺少显式末video duration时可以证明共同minimum，视频尾端仍未知。MP4/AAC/Opus及更广音视频时间语义继续按后续兼容和导出支持矩阵补证；本轮有限支持不代表这些组合已实现。显式保留的历史reader没有被全进程撤销，当前owner必须安装新revision对象。

局部定位不改变原顺序会话，也不是最终有状态预览游标；成功BGR帧计数不包含探测内部工作或失败转换。起点预读和完整审计各有独立包、压缩字节和解码帧预算；完整审计额外以定长页限制原生Block记录，逐流扫描时其他流的包也计入总工作量，恰好达到容量仍可通过额外未接纳的EOF/drain探测确认完成。native-frame字节限制在receive后检查，与BGR输出预算分开。原生时间解析仍限制为1,048,576次头检查、64MiB实际读取及4,096条轨道，恢复借用FILE位置；unknown-size输入可继续普通解码，但不能取得本轮采用资格。这些限制不约束全部探测I/O、内部分配或RSS，原生声明扫描不认证编码载荷或CRC。长录像打开、索引和定位成本、Windows11/MSVC、固定Windows vcpkg pin、广泛格式/尺寸兼容、匹配/导出及完整验收仍待补齐。

命令、版本和限制见 [首批实现证据](docs/evidence/2026-12-08-p1-bootstrap.md)、[依赖验证证据](docs/evidence/2026-12-08-p1-dependencies.md)、[媒体探测证据](docs/evidence/2026-12-08-p1-media-probe.md)、[顺序解码证据](docs/evidence/2026-12-08-p1-media-decode.md)、[元数据证据](docs/evidence/2026-12-08-p1-media-metadata.md)、[异常输入修复证据](docs/evidence/2026-12-08-p1-media-robustness.md)、[精确时间差证据](docs/evidence/2026-12-08-p1-time-difference.md)、[共同原点、索引及重放证据](docs/evidence/2026-12-08-p1-media-indexed.md)、[精确查找与独立定位证据](docs/evidence/2026-12-08-p1-media-locate.md)、[真实时间异常与有限起点证据](docs/evidence/2026-12-08-p1-media-start-evidence.md)、[原点采用与原生时间资格证据](docs/evidence/2026-12-08-p1-origin-adoption.md)、[视频末边界证据](docs/evidence/2026-12-09-p1-video-end.md) 和 [完整呈现审计证据](docs/evidence/2026-12-09-p1-timeline-evidence.md)。

2026-12-09从已推送的 `55127bc` 恢复重置后的临时工作目录，固定18个宿主依赖包大小/SHA通过，独立旧版本Debug基线16/16通过。当次为Debian13 / GCC14.2 / CMake4.5.1 / FFmpeg7.1.5 / OpenCV4.10；Ninja实际为1.13.0.git.kitware.jobserver-pipe-1，区别于此前1.13.2。该环境恢复、视频末边界17项矩阵及本次完整呈现审计的验证分别留证，均不替代Windows11验收。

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
| [依赖清单](docs/DEPENDENCIES.md) | 固定 vcpkg 基线、CPU 媒体库 features 及依赖 smoke 范围 |

## 技术路线

- C++、Win32：Windows 11 原生桌面程序（强制平台）；首选 x64 工程基线，具体版本/构建号及架构支持待实测，未承诺其他平台。
- OpenCV：用户自定义模板、图像预处理和模板匹配；不使用 YOLO 或其他深度学习识别模型。
- FFmpeg C API：视频解码、显示时间戳、精确定位、快速流复制和精确重新编码；不调用 ffmpeg.exe 执行核心业务。
- CPU 基线及可选 GPU 加速；默认 BALANCED（资源占用与处理速度平衡），解码/匹配/编码后端独立选择；建议 CMake、MSVC、vcpkg。
- 广泛分辨率兼容：不设置固定分辨率白名单，源录像、空间分析、GUI 预览及输出分辨率解耦；默认保留源显示尺寸与质量约束，实际支持范围待专项测试。

支持多游戏配置、逐帧与粗细两阶段检测、批量处理、时间轴编辑、不完整对局复核、每局独立输出。

## 项目进度

**四份文档已按用户指令冻结为 DF-01-2026-12-08：需求分析 v0.5、概要设计 v0.5、详细设计 v0.4、性能测试计划 v0.3。代码实现已获授权并进入 P1；路线图及进度台账现位于 docs/。**

DEC-13/14 登记广泛分辨率兼容和默认 BALANCED，DEC-15 登记 Windows 11 必需运行平台；DF-01 已登记为 FROZEN（见详细设计 §16.1），与业务 DEC/OP 独立；冻结不代表待验证参数或软件验收通过。专项方案定义 18 种候选录像尺寸、GUI/DPI 场景及 PT-01～PT-11；其 §4.3 提供 R/G/S→PT→AT 覆盖导航。这些是计划，不是实测支持声明或性能数据。复审请从本页文档索引打开完整 Markdown（GitHub Raw 可获取全文），勿以聊天预览或截断片段替代原文件。

文档覆盖 15 项 DEC、26 项有效 FR（FR-15 保留为撤销项）及 17 项 NFR。实施计划含 43 项稳定父任务（P1～P8 为 40 项实现/验证任务）；实际任务进度以 PROGRESS 为准，任务定义以 ROADMAP 为准。统一追踪和验收清单位于需求文档 §12；8 项开放问题及阻塞阶段位于 §11。首个工程增量已建立 C++20 core、诊断入口、单元测试、CMake presets 及 Windows 11 环境采集脚本。实际构建与测试结果见 [PROGRESS.md](docs/PROGRESS.md)，软件全项验收仍以需求 §12 为准。目标游戏及真实录像尚未指定，识别阈值、边界语义、准确率和加速性能均需验证。初始媒体依赖清单已固定，实际 Win11 依赖构建、项目许可证及分发验证尚待完成。

当前处于首批代码实现阶段，尚无经过完整 Windows 11 验收的可发布应用；未提供实测性能或完整兼容性结论。

## 首批代码

- `acgv_core`：带类型的稳定 ID、错误与 Result、受检整数运算、精确有理数时间比较/换算、半开帧区间、可选 PTS/帧身份、取消与 RAII。
- `acgv_bootstrap --version / --self-check`：只验证工程启动与真实 core API；尚未实现最终 Win32 GUI 或视频工作流。
- `acgv_core_tests`：六组独立运行期检查，Release 中仍有效；无媒体依赖的核心配置包含 `core.contracts`、`core.time_difference` 和 `bootstrap.self_check` 三项 CTest。
- `subtractTimestamps`：跨时基完整差值只舍入一次，极值先抵消、最终范围检查；无浮点或编译器专用128位整数依赖。新单测6组858检查，Debug/Release独立Fraction oracle各107,333项/0差异，原72,000项时间oracle回归通过。
- `acgv_dependency_smoke`：实际通过 FFmpeg 五库链接、头文件/运行库版本核对、CPU OpenCV 模板定位与 PNG 无损往返；提供固定宿主开发包准备脚本和构建信息记录。
- `acgv_media` / `probeMedia`：通过只读 custom AVIO 探测本地 MP4/MKV 的基础流信息、保留原始时间基/可选时间戳、验证显式选流，拒绝外部资源；C API 合成媒体的三组探测测试已通过。
- `SequentialVideoReader`：CPU 顺序解码、原始/best-effort PTS、真实显示索引、独立BGR8帧、真实EOF与取消/错误区分；CFR/VFR/B帧、奇数尺寸、SAR、色彩负向、色度位置与输入变更共九组640检查通过。
- 媒体元数据：保留容器/流原始标签、codec/pixel/color 信息、声道布局及未知状态、原始显示矩阵、文件身份/时间；稳定选择普通视频流并排除封面。六流 MKV、PNG 封面 MP4、旋转及元数据预算共五组396检查通过。
- 异常输入与资源边界：修复精确BGR预算误拒、有限容器截断和损坏MKV块头被误当作正常EOF的问题；容器结构检查有明确预算、取消及覆盖诊断。合法unknown-size输入与相同重复Tracks保持可用；五组342项真实媒体回归、十组9,256项结构检查通过。
- `TimelineOrigin` / `FrameIndexStore`：从容器及全部普通音视频流的起点提示中精确选择共同原点候选，状态保持 `Provisional` 或 `Unknown`；修订必须提高 timeline revision。索引按固定页存放元数据，保留原始时间戳、生产者质量和格式 epoch，显式记录重复/缺失/逆序，按相邻可靠帧起点补半开末边界；EOF 尾端保持未知。八组147检查通过。
- `IndexedVideoReader`：顺序解码与有预算索引集成；按已接受的 `FrameKey` 在独立会话中从头重放，逐帧核对原始身份、格式 epoch 及 SHA-256 像素/格式证明，并复核源快照。CFR/VFR/B帧、重复/负 PTS、显式多流、预算、取消和冲突共十组755检查通过。
- `frameAtOrAfter`：在完整且全序列无时间戳异常的索引上，精确比较原始有理数时间，返回首个起点不早于请求的帧；不先换算舍入，不应用暂定原点。早于首帧时按 ceil 语义返回首帧，晚于最后帧起点时因尾端未知返回 `TimestampUnreliable`。八组181检查通过。
- `locateFrame`：为具备完整证明、可靠原始 PTS 和单一格式 epoch 的索引尝试独立局部 seek，flush 后逐帧核对原始身份与像素/格式证明，再赋予全局显示索引；不满足条件、对齐失败或超出局部尝试预算时重新从头回放。取消和源冲突保留错误。此前真实 FFV1 CFR/VFR 各6次通过非零候选位置的局部定位，MPEG4 B帧为5次局部定位、1次从头回放；本增量加入下面两种真实异常，定位测试扩为九组491检查。
- 真实缺失/逆序 PTS：完整 FFV1/MKV 夹具分别保留真实缺失的 original/best-effort PTS 和 `1040→1020` ms 逆序，编码载荷及独立像素真值不变。生产索引保留六张画面与时间异常，拒绝不可靠的时间查找，按已接受的全局 `FrameKey` 从头回放并验证像素；不会用平均 FPS、显示索引或其他时间戳补造可靠时间。
- `collectStartEvidence`：为全部普通音视频流独立从头有限预读，保留首个未丢弃帧/样本的原始时间和精确样本偏移。当前支持 FFV1/MPEG4 视频及受限 Matroska PCM_S16LE；17个样本偏移和纳秒时基真实夹具验证不先按毫秒舍入。含 padding 的 laced Block、未知物理位置、未验证的初始 padding/跨帧 skip 保持 `Unknown`，其他音频编解码器及 MOV/MP4 音频语义保持 `Unsupported`。十二组1,156检查覆盖空流、全流候选、预算及失败；只有所有普通流均已观察或真 EOF 为空，且至少一流有有效起点，才返回共同候选。

本起点证据增量完整媒体配置 Debug/Release 各14/14项 CTest通过；ASan/UBSan通过12/12项（core两项、media十项，关闭bootstrap与依赖smoke）。九条configure/build/ctest命令均退出0，59份源码/构建输入在最终验证前后保持一致；定位九组491检查、起点证据十二组1,156检查在三配置一致通过。LeakSanitizer关闭未验证，宿主第三方共享库未重新插桩。P1 的16个工程子项仍为10项DONE、5项BLOCKED、1项IN_PROGRESS；P1-T05-S04及其父任务均保持 `IN_PROGRESS`，43项稳定父任务口径不变。

实际测试环境为 Linux/GCC，提供公共核心、依赖、探测、受限顺序解码、元数据、异常输入、索引、独立定位及有限起点证据的补充工程证据。`collectStartEvidence` 不修改既有 O、timeline revision 或索引；其共同候选不证明后续没有更早时间戳，也不升级为可信原点或最终剪辑边界。共同原点仍为 `Provisional` / `Unknown`，EOF 最后一帧排除末时间仍未知；下一步继续建立这些可信边界及更广音频 priming/延迟/尾端的证据规则。

局部定位不改变原顺序会话，也不是最终有状态预览游标；成功 BGR 帧计数不包含探测内部工作或失败转换。起点预读预算仅覆盖显式循环的包、压缩字节和解码帧，独立 native-frame 字节限制在 receive 后检查，与 BGR 输出预算分开；这些限制不约束全部探测 I/O、FFmpeg 内部配置/分配或进程 RSS。容器检查不认证任意编码载荷/CRC，也不证明 unknown-size 文件完整；长录像打开、索引和定位成本仍需实际测量。Windows 11/MSVC、固定 Windows vcpkg pin、广泛格式/尺寸兼容、匹配/导出及完整验收仍待补齐。

命令、版本和限制见 [首批实现证据](docs/evidence/2026-12-08-p1-bootstrap.md)、[依赖验证证据](docs/evidence/2026-12-08-p1-dependencies.md)、[媒体探测证据](docs/evidence/2026-12-08-p1-media-probe.md)、[顺序解码证据](docs/evidence/2026-12-08-p1-media-decode.md)、[元数据证据](docs/evidence/2026-12-08-p1-media-metadata.md)、[异常输入修复证据](docs/evidence/2026-12-08-p1-media-robustness.md)、[精确时间差证据](docs/evidence/2026-12-08-p1-time-difference.md)、[共同原点、索引及重放证据](docs/evidence/2026-12-08-p1-media-indexed.md)、[精确查找与独立定位证据](docs/evidence/2026-12-08-p1-media-locate.md) 和 [真实时间异常与有限起点证据](docs/evidence/2026-12-08-p1-media-start-evidence.md)。

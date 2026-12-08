# 详细设计

- 项目名称：auto-cut-game-video
- 文档版本：v0.4
- 初版日期：2026-12-06
- 修订日期：2026-12-08
- 状态：FROZEN；2026-12-08（Asia/Singapore）用户确认的基线 DF-01-2026-12-08，记录见 §16.1；实现/构建/测试证据独立维护于 PROGRESS
- 上游文档：[需求分析 v0.5](REQUIREMENTS.md)、[概要设计 v0.5](DESIGN.md)
- 上游版本定位：本冻结登记提交内的需求 v0.5、概要设计 v0.5；冻结前完整候选依据为[提交 e3778477](https://github.com/ncut-d1z/auto-cut-game-video/commit/e3778477e12701595101ac14fc5eef7185717848)，基线定位规则见 §16.1
- 配套：[分辨率兼容与性能专项测试方案 v0.3](PERFORMANCE_TEST_PLAN.md)、[代码实现路线图](ROADMAP.md)、[项目开发进度](PROGRESS.md)
- 验收依据：需求分析 §12 唯一追踪矩阵（AT-Fxx、AT-Nxx、AT-R01）
- 修订历史：v0.1（2026-12-06）建立可供后续 C++ 实现的模块级、算法级和接口级设计；v0.1 复评修订（2026-12-07）将文档冻结事项归为 DF-01，补充接口输入/返回类型、详细设计导航索引，并统一有理数换算、去抖边界与取消竞争语义。未改变上游业务决策、需求或验收状态；v0.2（2026-12-07）根据新确认的 DEC-13/14 和 NFR-11～17 增加分辨率适配、空间分析、资源平衡、独立后端、测量与专项测试，未执行软件验收；v0.2 复评补充（2026-12-07）明确 ROI 互斥判定及专项编号导航；再次复评补充 schema 总表交叉引用和 ON 设备选择细节，不改变业务决策、精度或质量约束；v0.3（2026-12-08）落实 DEC-15/NFR-01 的 Windows 11 强制平台约束，增加原生构建、实际 GUI 与干净部署验收及 AI Agent 路线/进度入口；v0.4（2026-12-08）按用户指令冻结 DF-01-2026-12-08、迁移路线/进度入口至 docs，并登记开始实现授权；不改变业务约束或验收条件。

## 1. 设计范围与约束

本文细化概要设计，保留 DEC-01～DEC-14 并落实 2026-12-08 正式新增的 DEC-15，不恢复已撤销的 FR-15，不增加实时录制、云处理、深度学习或通用非线性编辑。用户已于 2026-12-08 明确要求冻结需求分析、概要设计、详细设计及专项测试方案，并开始代码实现；DF-01 已登记为 FROZEN（见 §16.1）。DF 属于文档过程事项，不属于需求 DEC 或业务开放问题 OP；文档冻结和实现授权分别记录，均不自动关闭 OP 或通过软件验收。若本文与上游有冲突，以上游为准，记录冲突并先处理，不自行改变需求。

确定的技术路线为在 Windows 11 客户端正常运行的原生桌面 C++/Win32、OpenCV 模板匹配、FFmpeg C API、CPU 独立运行与可选 GPU。Windows 11 为强制运行验收环境；具体发行版/构建号及架构支持按 OP-06 验证，首选 x64 原生构建，Windows 10/ARM64 等不属于本轮必须支持的范围。广泛分辨率兼容及默认 BALANCED 已确认；识别精度、源时间轴、选定剪辑边界及输出质量为前置约束，性能策略不得隐式修改这些语义。建议的 C++20、MSVC、CMake/vcpkg、Direct2D/DirectWrite、JSON、Windows 11 x64 工程基线、默认编码器和资源预算仍按 OP-01～OP-08 的门禁验证。本文的类名、接口、字段、伪代码和配置扩展是冻结的实现设计依据，仍允许在既有约束内落实具体工程细节；它们不代表现有源码、已发布 ABI、已经锁定的依赖版本或已经通过的测试。文中所有数值示例不是实测阈值或性能承诺。

文档采用单人项目维护方式：一个权威需求追踪矩阵、一份业务开放项台账（均在需求文档）；本文 §15.1 仅提供详细设计导航映射，不维护另一份验收状态。文档冻结过程事项单列于 §16.1，不另设审批、干系人或团队流程。

## 2. 工程组织、依赖与构建

### 2.1 目录及构建目标

延续概要设计 §3.1，按以下目标结构逐步组织；实际已创建文件和完成状态以仓库及 PROGRESS 为准：

```text
include/acgv/
  core/{result,error,ids,time,rect,job,model}.hpp
  media/{reader,frame_index,preview}.hpp
  profile/{profile,template_asset,validator}.hpp
  vision/{matcher,prepared_template}.hpp
  analysis/{analyzer,coverage}.hpp
  temporal/{event_builder,match_pairer}.hpp
  editing/{clip_editor,history}.hpp
  export/{exporter,stream_policy}.hpp
  storage/{project_store,analysis_store}.hpp
  diagnostics/{logger,metrics}.hpp
src/
  core/
  media/{ffmpeg_raii,probe,decoder,frame_index,seek,conversion,preview}.cpp
  profile/{profile,validator,template_asset}.cpp
  vision/{opencv_matcher,score_validity,template_cache}.cpp
  analysis/{dense_scan,coarse_scan,refine_scan,ordered_results}.cpp
  temporal/{event_builder,match_pairer,boundary_resolver}.cpp
  editing/{clip_editor,history}.cpp
  export/{export_plan,stream_copy,precise_encode,audio_trim,mux,verify,output_transaction}.cpp
  storage/{project_store,analysis_store,migration,exchange}.cpp
  diagnostics/{logger,metrics}.cpp
  app/{application,job_scheduler,commands}.cpp
  ui/{main_window,video_view,roi_editor,timeline,match_list,task_list,dialogs}.cpp
  main.cpp
tests/{unit,integration,fixtures,gui}/
resources/
scripts/
CMakeLists.txt
CMakePresets.json
vcpkg.json
```

目标划分：

| CMake 目标（建议） | 依赖及输出 |
|---|---|
| acgv_core | 标准库；公共值类型、错误、时间、任务契约 |
| acgv_media | core；FFmpeg 库；解码、索引、预览数据、像素转换 |
| acgv_profile | core；JSON、图像资产读写所需 OpenCV；配置 |
| acgv_vision | core、profile；OpenCV core/imgproc；识别 |
| acgv_analysis | core、media、profile、vision；检测流水线 |
| acgv_temporal | core；纯时序算法及边界解析所需抽象索引 |
| acgv_editing | core、temporal；编辑及历史 |
| acgv_export | core、media；FFmpeg C API；切割与验证 |
| acgv_storage | core、profile；JSON；工程、检测记录与版本迁移 |
| acgv_diagnostics | core；日志和评估 |
| acgv_app | 上述业务库；任务调度、命令与应用协调 |
| acgv_ui / auto-cut-game-video | app、Win32/Common Controls、候选渲染和音频后端；桌面入口 |
| acgv_unit_tests / acgv_integration_tests | 对应业务库；无需 Win32 窗口，可由 CTest 运行 |
| acgv_bench（候选独立命令行测试程序） | 复用业务库及测量器，模块/端到端基准，无需启动 GUI；不作为最终用户的 ffmpeg.exe 替代调用 |

不允许 core 或业务库依赖 UI。media 和 export 中的 FFmpeg 句柄、vision 中的 OpenCV 临时对象留在各自实现；跨模块交换稳定的值类型与带所有权的只读图像。storage 不直接启动任务，temporal 不直接打开文件。图形界面仅通过 app 调用业务接口。

P1 拟使用 CMake presets 的 x64 Debug、Release、CPU-only 及测试配置；可选硬件功能以编译开关和运行时能力两级检测。依赖由锁定清单或等效可复现机制管理，不能仅写「最新版」。实际工具链、依赖版本、FFmpeg configure 参数和支持矩阵由 OP-06/07 决定。测试夹具生成可使用 C++ 测试辅助程序；核心应用不调用 ffmpeg.exe、不依赖 Python。具体测试框架（如 Catch2/GoogleTest 或自有小型框架）在 P1 选定，不额外引入需求。

### 2.2 公共工程规范

Windows 11 平台实现约束：P1 核实真实 Windows 11 客户端开发/验证环境、OS 发行版/构建号/架构、MSVC 与 Windows SDK/CMake/vcpkg 的实际版本，优先构建 CPU-only x64 原生目标；锁定依赖并记录 Debug/Release 构建、CTest 与实际启动 smoke。P5 在 Windows 11 上测试 Win32 GUI 及 DPI/核心工作流；P8 在无开发工具且不依赖专用 GPU 加速的干净 Windows 11 客户端环境验证实际 Release 部署包。真实 Windows 11 VM 可作为证据但需记录硬件/显示局限。仅以 Windows Server runner、WSL/Linux 或交叉编译成功不得替代 Windows 11 运行验证；无相应环境则保留未验证/阻塞，并及时请求用户协助。具体命令、依赖任务及证据管理见 [ROADMAP.md](ROADMAP.md) §2.3 与 [PROGRESS.md](PROGRESS.md)。

命名空间 acgv；值类型可复制，持有 FFmpeg、线程、窗口、文件和 GPU 资源的对象 move-only 或不可复制；析构不抛异常。禁止裸 owning pointer；C API 以 RAII 包装。对外错误用 Result，异常只在模块内部或第三方边界捕获转换。release 路径必须校验用户输入，不依靠 assert。配置与媒体数据可能损坏，所有乘法、索引、整数换算和图像分配先检查范围。代码日志不得默认记录像素、截图或无关私密数据。

## 3. 公共值类型、数据模型与接口

### 3.1 基础类型

以下 C++20 风格声明是逻辑接口草案；实际实现可调整组织，但不改变行为契约。std::expected 属于 C++23，不作为 C++20 基线依赖。

```cpp
namespace acgv {
using FrameIndex = std::uint64_t;
struct Rational { std::int32_t num, den; }; // num > 0, den > 0
struct Timestamp { std::int64_t ticks; Rational timeBase; };
struct PixelRect { std::int32_t x, y, width, height; };
struct NormalizedRect { double x, y, width, height; };
struct Size { std::int32_t width, height; };
enum class EventType { Start, End };
enum class ScanPhase { Dense, Coarse, Refine };
enum class DetectionStatus { Hit, Miss, InvalidCandidate, Failed };
enum class TimestampQuality { Original, BestEffort, Unavailable, Unreliable };
enum class MatchStatus {
    Complete, MissingStart, MissingEnd, Ambiguous, Invalid, Excluded
};
enum class ReviewStatus { AutoConfirmed, NeedsReview, UserConfirmed };
enum class ExportMode { FastCopy, Precise };
enum class JobStatus {
    Queued, Running, Cancelling, Succeeded, SucceededWithWarnings,
    Failed, Cancelled
};
enum class ErrorCode {
    InvalidArgument, InvalidConfig, InvalidCandidate, Unsupported,
    IoError, ResourceExhausted, DecodeError, EncodeError, MuxError,
    TimestampUnreliable, Conflict, NeedsReview, Cancelled, InternalError
};
struct Error {
    ErrorCode code;
    std::string message;
    // optional: jobId, sourceId, streamIndex, frameKey, fieldPath,
    // underlying library + raw error code and diagnostic text
    // optional: persistedEvidenceRef, terminalJobRef (see §3.5)
};
template<class T> using Result = std::variant<T, Error>;
// 对 void 结果使用 std::monostate 或独立 Status。
}
```

ID 采用不随显示名称或列表排序变化的稳定字符串（候选 UUID）；sourceId、profileId、analysisId、eventId、matchId、jobId 区分类型或校验归属。revision 表示已持久化或内存中的不可变版本，不能用修改时间代替。ID 不从媒体路径直接生成，以免移动文件导致关联全部失效。所有持久化枚举采用固定字符串，不依赖 C++ 枚举整数值。START/END 的 JSON 值保持概要设计约定。

### 3.2 核心记录

| 数据类型 | 必需信息与约束 |
|---|---|
| MediaSource | sourceId、路径、文件大小、修改时间、可用文件身份及可选内容哈希、streams、selectedVideoStream、统一 origin、duration（可未知）、timelineRevision |
| StreamInfo | streamIndex、媒体类型、codecId/name、timeBase、start/duration（可未知）、视频尺寸/显示变换或音频采样率/声道布局、元数据与 disposition |
| FrameKey | sourceId、streamIndex、timelineRevision、optional displayIndex、optional originalPTS、optional bestEffortPTS、timeBase、timestampQuality；本次使用的有效显示时间及来源可追溯 |
| DecodedFrame | FrameKey、只读像素缓冲（width、height、stride、format）、帧持续时间或下一帧边界（可未知）、displayTransform、formatEpoch |
| FrameBoundary | 源和流身份、timelineRevision、帧开始或 EndOfMedia 标识、可验证显示帧索引与时间；不能用伪造帧标识表示 EOF |
| GameProfile | schemaVersion、profileId、revision、name、referenceSize、templates、analysis、temporal、boundaries |
| PatternTemplate | ID、事件类型、启用、参考帧来源、模板资产相对路径与哈希、参考尺寸及 sourceRoiPx、searchRoiNormalized、method、preprocess、threshold、coarseThreshold、scaleMode、scales |
| FrameDetection | analysisId、FrameKey、templateId、phase、status、optional score/bbox/scale、scoreDirection、effectiveThreshold、analysisGeometryRef、diagnostic；bbox 以源显示栅格表达，可附分析栅格原框；Hit/Miss 均有真实有效分数及框，InvalidCandidate/Failed 不伪造分数 |
| FrameCoverage | analysisId、显示帧区间或可验证帧标识、相位、是否已实际匹配及原因；覆盖可按模板及类别计算 |
| PatternInterval | ID、eventType、firstHit、lastHit、optional endBoundary、distinctHitCount、templateIds、各模板最佳证据、覆盖与边界质量、confirmation、diagnostics |
| GameEvent | eventId、intervalId、eventType、anchorFrame、anchorRule、confirmation、conflictIds、diagnostics |
| MatchInterval | matchId、analysisId/sourceId、optional start/endEventId、optional start/endBoundary、原始 status、reviewStatus、diagnostics、revision、人工裁决记录 |
| ClipRequest | requestId、matchId、revision、sourceId 与媒体身份、requested/selected boundaries、mode、streamPolicy、编码参数、outputPath、输出冲突策略 |
| ExportPlan | request snapshot、计划开始/结束、各流处理及映射、预计偏差、需要确认项、能力验证、源身份及版本 |
| ExportResult | jobId、requestId、状态、输出路径、实际边界与质量、验证信息、流映射、音视频时间轴摘要、警告/错误、耗时 |
| Project | schemaVersion、projectId、revision、sources、profile snapshots、analyses、match revisions、export requests/results、界面可恢复状态 |

不把不同方法或模板的 score 当作可比较的概率。缺失值使用 optional/null，不以 0、空矩形或 FPS 推算冒充。时间点记录相对于统一媒体原点的显示时间；duration、索引、边界可能未知。帧 ID、索引、顺序号、压缩包序号各自独立。检测覆盖中的未抽样与 Miss 不相同。

### 3.3 服务方法契约

```cpp
// 类型与返回形态示意；构造、依赖注入及 noexcept 等待实现细化。
class IMediaReader {
public:
    virtual Result<MediaSource> probe(const SourcePath&, std::stop_token) = 0;
    virtual Result<ReadOutcome> readNext(std::stop_token) = 0; // Frame or EOF
    virtual Result<SeekOutcome> seek(const SeekTarget&, std::stop_token) = 0;
    virtual ~IMediaReader() = default;
};
class ITemplateMatcher {
public:
    virtual Result<PreparedTemplates> prepare(const ProfileSnapshot&,
        const ImageFormat&, std::stop_token) = 0;
    virtual Result<FrameDetection> match(const DecodedFrame&,
        const PreparedTemplate&, ScanPhase, std::stop_token) = 0;
    virtual ~ITemplateMatcher() = default;
};
// Result<AnalysisSummary> IAnalyzer::run(source, profile, options, sink, stop)
// Result<EventSet> IEventBuilder::build(orderedEvidence, temporalConfig)
// Result<MatchSet> IMatchPairer::pair(events, boundaryResolver, config)
// Result<EditRevision> IClipEditor::apply(command, expectedRevision)
// Result<ExportPlan> IVideoExporter::plan(request, stop)
// Result<ExportResult> IVideoExporter::execute(plan, stop)
// Result<ProjectSnapshot> IProjectStore::load(path, stop)
// Result<Revision> IProjectStore::save(snapshot, expectedRevision, stop)
// Result<JobId> IJobScheduler::submit(task)
```

readNext 的 EOF 是成功的终止结果，与 Error、Cancelled 不同。match 对合法帧的 Hit/Miss 返回正常记录；前置条件合法但全部候选退化时返回带 InvalidCandidate 状态/诊断的记录（允许 ErrorCode::InvalidCandidate 由适配层转换为该记录），不能混入正常 Miss。InvalidConfig、I/O、资源或库异常按独立错误处理。analysis 将每个已分配序列号最终归档为结果、明确失败或取消；不允许排序器永久等一个丢失结果。

大数据通过 sink/迭代器分页提交，不从 run 返回全帧像素。每个源解码会话为单 worker 所有，FrameBuffer 使用 shared_ptr<const ...> 或等效持有者；借用视图不可超过缓冲生命周期。PreparedTemplates 不可变、可共享；worker/GPU context 及临时缓冲独立。Cancellation 由 stop_token 和受控 IO interrupt 协作实现，不能跨线程释放正在使用的句柄。异常转换、线程及生命周期遵守概要设计 §10.2～10.4。

### 3.4 数据不变量与检查点

进入模块前检查 sourceId/streamIndex/timelineRevision 与 analysis/profile revision 的一致性；在人工编辑后、导出计划创建及执行前重新检查。所有有效矩形采用像素半开范围 [x,x+w)×[y,y+h)。所有导出区间采用显示帧半开区间 [start,end)，禁止 start≥end。未确认排除策略、未知边界、冲突、未裁决不完整区间不能自动导出。原始检测证据不可变；修改生成 revision。成功输出必须经验证与无覆盖提交。

### 3.5 接口输入、返回类型及部分结果契约

本节补足 §3.3 中的逻辑类型。字段为候选 C++ 值类型或只读句柄，不冻结 ABI；与 §3.2 同名字段沿用其语义。ID、revision、证据引用不可用列表下标、临时指针、空字符串或当前时间冒充。证据引用（EvidenceRef）指向已写入、可验证的 manifest/分块及其身份，必要时包含记录数、哈希、覆盖和完整性状态；未写入的数据不得声称可恢复。可选值使用 optional/null。

| 类型 | 主要字段 / 表示 | 语义及约束 |
|---|---|---|
| SourcePath | 本地 Unicode 文件路径值、可选预期源身份 | 路径非空；probe 后建立 MediaSource；不能以 URL 代替本地路径 |
| Revision | 稳定、不透明的版本标识（作用域由对应实体 ID 确定） | 不可变版本，不依赖可编辑名称或时钟；expectedRevision 用于冲突检测 |
| JobId | 唯一且稳定的任务标识 | submit 接受任务时生成；retry 新 ID，历史结果仍可查询 |
| ReadOutcome | 带标签的 variant：Frame(DecodedFrame) 或 EndOfStream(EOF 信息、可选已验证末边界) | 仅真 EOF 产生 EndOfStream；重复读取已到 EOF 的会话不得产生新帧，直到重新 seek 或打开；错误与取消走 Result 的 Error 分支 |
| SeekTarget | 带标签的目标：MediaTime（统一相对时间及时间基）、DisplayIndex、FrameKey 或 EndOfMedia；含源/流/timelineRevision、定位要求 Exact 或 PreviewApproximate | 每次仅一种目标；精确定位须可验证目标；近似仅用于显式允许的预览，禁止用来生成帧精确导出边界 |
| SeekOutcome | 带标签的 LocatedFrame(DecodedFrame、请求目标、实际 FrameKey、定位质量 Exact/Approximate、可选偏差、诊断) 或 AtEnd(已验证 EndOfMedia) | 返回已定位的真实画面，后续 readNext 从其后的下一显示帧继续，不重复目标帧；AtEnd 后 readNext 返回 EOF；Exact 请求不能以 Approximate 成功替代；不可靠或失败定位返回 Error，原位置不保证保留 |
| ImageFormat | 当前处理栅格 Size、pixelFormat、通道数/色彩约定、displayTransform、formatEpoch、可选 AnalysisGeometry | 原生解码/截图使用源显示栅格；分析图经明确变换与源 FrameKey 关联；变更使相关模板缓存重新校验 |
| AnalysisGeometry | sourceDisplaySize、activeRect、sourceSearchRect、analysisSize、实际比例、栅格偏移、插值、formatEpoch、phase | 明确源/分析栅格双向映射；任何空间处理不改变 FrameKey/PTS；原始 ROI 及输出仍在源坐标 |
| PerformanceSettings / EffectiveResourcePlan | mode、请求及已解析线程/并发/队列/预算、后端策略、设备及实际选定方案、质量约束、选择/回退依据 | 独立于 GameProfile 的资源配置；任务开始生成快照；可在不改变质量与证据语义时调度调整并记日志 |
| ProfileSnapshot | 只读 GameProfile、profileId/revision、内容哈希、已验证的资产引用 | 任务开始冻结；后续 GUI 修改不影响已提交任务 |
| PreparedTemplate | templateId、profile revision/asset hash、ImageFormat、合法尺度缓存、方法、方向、有效阈值及退化检查统计 | 无共享可写临时缓冲；所有者保证缓存生命周期 |
| PreparedTemplates | profile/format 身份、按模板 ID 索引的不可变 PreparedTemplate 集合、准备诊断 | 可共享的缓存快照；启用模板无合法候选尺度等前置条件错误须在 prepare 报出，不当作 Miss |
| AnalysisOptions | 策略 DENSE/COARSE_TO_FINE、逐相位空间配置、冻结的参数与质量约束、EffectiveResourcePlan | 与 profile 一致；仅显式、合法的任务配置可覆盖；实际参数、空间映射、资源/后端调整记录至 manifest |
| AnalysisSink / OrderedEvidence | 按源和 analysisId 分页提交的 FrameBatchResult、FrameCoverage、索引、终态；只读有序迭代器/证据引用 | sink 失败返回明确 Error；已提交的记录可追溯；缺失序列不得被当作阴性，见 §7 |
| AnalysisSummary | analysisId、source/stream/timelineRevision、profile revision/hash、策略/后端、覆盖/统计、manifest EvidenceRef、告警、完成质量 | 正常完成返回 Succeeded 或 SucceededWithWarnings 对应的摘要；有序证据不包含全部像素；空事件不意味着无覆盖或任务失败 |
| EventSet | analysis/source/stream/timeline/profile 身份、模式区间引用、confirmed/unconfirmed/ambiguous 事件、ConflictMarker 列表、覆盖质量、诊断 | 空事件集合是合法值；Unknown 或未确认候选保留，冲突标记不丢失；不因无匹配返回 Error |
| MatchSet | 同一分析身份、MatchInterval 集合、冲突/重叠关联、缺失边界/覆盖诊断、revision 或候选版本 | 空对局集合为合法值；MissingStart/MissingEnd/Ambiguous 是业务候选，不是接口失败；不能跨源配对 |
| EditCommand | projectId/analysisId、受影响 matchId 集合、expectedRevision、命令类型、合法载荷和旧值校验 | 与 §9 一致；批量/重新配对为一个事务，冲突或无效操作不改变状态 |
| EditRevision | projectId/analysisId、前后 revision、命令/反向操作记录、受影响候选 ID、新只读候选快照或其引用 | 成功表示原子应用了编辑；业务待复核状态可以存在，但不得把无效区间标成可导出；失败不产生生效修订 |
| ProjectSnapshot | projectId/revision、只读 Project、profile/analysis/edit/export 证据引用、源身份及迁移/加载诊断 | load 成功返回通过结构校验的快照；源缺失/变更可作为待重定位诊断而非可用媒体；失败不替换现有工程 |
| TaskRequest（§3.3 的 task） | 任务类型、冻结参数/输入 revision、依赖 jobId 列表、资源请求、输出约束 | 由调度器校验后接受；运行态/stop_source 不由调用方伪造；submit 返回 JobId 只表示入队，不表示任务执行成功 |

接口结果分类统一如下：

| 场景 | 返回与状态记录 |
|---|---|
| 正常完成或合法空结果 | Result 的 T 分支；允许合法的未命中、真 EOF、空 EventSet/MatchSet；任务结束时 Succeeded 或有明确警告的 SucceededWithWarnings |
| 局部无效匹配但任务继续 | FrameDetection(InvalidCandidate) 或明确 Failed 记录及诊断，覆盖按 §8.1；不等于 Miss，不因单帧异常自动把整任务判成功或失败 |
| 业务候选待复核 | EventSet/MatchSet 的候选、ReviewStatus 与诊断仍为有效业务结果；导出计划缺裁决时返回 NeedsReview 或携带不可执行的计划及确认项，execute 必须拒绝未确认计划 |
| 参数、媒体、IO、资源、冲突等调用失败 | Result 的 Error 分支，包含 ErrorCode 和诊断；已启动任务记 Failed；参数校验未入队时不产生虚构任务终态 |
| 取消 | 未完成的调用返回 Error(Cancelled)，已启动任务清理后记 Cancelled；不能返回正常 EOF 或已完成成功值；已不可逆提交成功的竞争例外仅按 §12.1 处理 |
| 失败/取消但部分证据已保存 | Result 仍走 Error 分支；通过可选 persistedEvidenceRef、terminalJobRef 或由调度器按 jobId 查询已持久化的 Partial/Cancelled manifest、覆盖/统计、错误或 ExportResult；绝不把部分摘要包装为完整成功 |
| 成功导出/保存 | 仅验证与提交完成后返回 ExportResult 或已保存 Revision；失败/取消时可查询独立终态记录和临时文件处置情况，不伪造成功路径或输出身份 |

局部错误若已被明确记录、任务按支持策略完成且输出仍满足约定，可以使用 SucceededWithWarnings；不可恢复错误、提前终止或无法完成必需的验证不得借此升级为成功。Result<T> 不允许同时宣称 T 成功和 Error 失败；部分数据通过独立证据/终态记录保留。任务进度与最终业务结果独立，submit 返回的 JobId 可用于 cancel、查询状态及 retry；未入队失败无 JobId。上述规则不改变概要设计 §10 的线程、资源、取消或返回值契约。

## 4. FFmpeg 媒体层与统一时间轴

### 4.1 对象生命周期与文件探测

`InputSession` 封装 AVFormatContext、选定 AVCodecContext、AVPacket、AVFrame；使用 avformat_open_input、avformat_find_stream_info、avcodec_find_decoder、avcodec_parameters_to_context、avcodec_open2。AVFormatContext 由 avformat_close_input 释放；codec/frame/packet 等按对应 free 函数释放；转换器用 sws_freeContext/swr_free；AVBufferRef 用 av_buffer_unref。所有函数调用检查返回值。构造中途失败仍释放已分配资源。FFmpeg 错误文本通过 av_strerror 等转换并保留原始错误码。

路径由 Win32 Unicode 路径对象统一处理；仅向 FFmpeg 传经过验证的编码路径或使用经过验证的自定义 AVIO。仅接受本地普通文件，不把用户输入当网络 URL，不从网络打开播放列表的外部引用；容器/协议白名单和自定义 IO 支持在 P1 测试。输入以只读打开，处理前核对身份；若任务期间文件被修改或替换则停止使用旧索引、记录 SourceChanged（归入 Conflict），禁止生成基于过期数据的成功导出。

probe 收集所有流，不把封面 attached_pic 当主视频；候选默认主视频由常规视频流和用户选择确定，多个可用视频流时 UI 显示选择。格式 duration 与 avg_frame_rate 仅作提示，不能作为实际帧数或帧时刻的权威来源。音频、字幕、附件等由 streamPolicy 管理。

### 4.2 时间值与媒体原点

对源流时间戳 p 和时间基 n/d，真实媒体时间为 p·n/d。统一相对时间 t = p·n/d - O，O 是一个源媒体共同原点而不是各流分别归零的偏移。

建议 P1 先验证以下原点策略：可信的容器 start_time（AV_TIME_BASE 单位）可用时记录为 O；不可用时，通过探测/有限预读获取各相关常规音视频流最早可验证的显示/样本时间，选定并记录统一原点及可靠性。预读结果不足时保持暂定状态，不能假装首帧一定是零；若需修订原点，创建新的 timelineRevision 并使旧索引和分析不可直接使用。原点选择独立于每次导出的音轨选择，不因取消音轨而改变。允许相对时间为负（例如编码预滚）；媒体有效剪辑范围由实际显示视频边界而非机械裁剪到 0 决定。首版不承诺修复损坏时间轴。

权威数据保存原始整数 ticks、有理数 timeBase 与 O；比较时间使用 av_compare_ts 或等价的检查溢出的有理数比较，换算使用 av_rescale_q/av_rescale_q_rnd 等，明确舍入方向及 AV_NOPTS_VALUE 处理；不把 double 秒作为关键帧定位、边界裁剪或音频采样的唯一依据。毫秒配置用整数，粗采样频率解析成受限的十进制有理数；计算目标时刻避免累计浮点误差。GUI 秒数只作显示。输出时间基量化允许的误差需在 P4 按 OP-04/05 锁定。

### 4.3 解码循环、帧索引及边界

解码遵循 send/receive 协议。下列伪代码强调数据不能在 EAGAIN 时被丢弃：

```text
open input, decoder
while read_packet:
    check stop and input identity periodically
    if packet.stream != selected_video: release packet; continue
    keep packet alive until accepted
    repeat:
        send_packet(packet)
        if EAGAIN: drain receive_frame until EAGAIN/EOF; retry SAME packet
        else if error: record and handle failure; break
        else: accepted; release packet; break
    receive_frame repeatedly until EAGAIN/EOF
on true demux EOF:
    submit NULL packet (handle EAGAIN by draining)
    drain until decoder EOF
on read error or cancel:
    do not report true EOF; mark incomplete coverage; terminate safely
```

实际实现保护无进展循环；EAGAIN 不是成功接受输入。每个 receive_frame 成功才产生显示帧记录，并立即转成独立持有缓冲或在引用有效期内处理。decoder 输出的显示顺序以受支持的解码行为和 PTS 交叉校验；DTS 仅用于压缩包解码顺序。完整从头扫描时每个显示帧递增 displayIndex（起点 0）；未显示的压缩包不增加该计数。保留 originalPTS；若缺失可使用 best_effort_timestamp，标明来源；二者不一致、缺失、重复、逆序或跳变记录异常，不用 displayIndex/fps 补造可靠 PTS。

建议 FrameIndexStore 使用 append-only 定长/分块记录及稀疏时间索引，保存 displayIndex、原始/有效时间戳、持续时间质量、formatEpoch、关联可验证随机访问点的候选位置。索引不保存全部像素。原始 PTS 重复时以显示顺序区分帧；无法在局部 seek 重新识别帧时不能凭 PTS 选一个。可通过从头重放确定 displayIndex；时间重复导致输出编码或音频边界不可靠时限制精确导出，不强制修复为人为新时间轴。

帧的排除末边界优先取下一显示帧的可靠起始时间；真实 EOF 时最后一帧可依据可信 duration/媒体尾端确定 EndOfMedia。若不可靠则标记未知，不能用平均 FPS 无条件补齐。正向索引记录可在后一帧到达后补充上一帧的结束边界；一帧延迟或小型元数据缓存即可。覆盖状态与索引可用性独立：粗扫描可能解码每帧并建立索引，但只匹配部分帧。

### 4.4 Seek 与逐帧预览

`SeekTarget` 可由可靠时间、FrameKey/displayIndex 或 EndOfMedia 表达。先查询同一 timelineRevision 的索引，定位目标之前可解码的随机访问候选；调用 avformat_seek_file 或经过验证的等价 API，清理残留包、调用 avcodec_flush_buffers，重新按显示顺序解码。seek 成功不代表目标帧已到达。

若候选位置有可验证的唯一时间戳及索引对应，逐帧对齐并确认目标身份；不可靠时回退到更早的已知索引锚点，仍无法确认则从头顺序解码。索引未完成的预览可返回真实画面和 PTS，但 displayIndex 为 unknown；GUI 不能以局部从零编号显示全局帧号。目标超出范围、seek 不支持、时间戳异常须明确返回状态。上一帧优先使用小型缓存，未命中时按同一规则重新定位，不能简单减 1/FPS。

### 4.5 像素及显示坐标

FFmpeg 解码原始格式可能为 YUV、多平面、不同 bit depth 或硬件帧。使用 swscale/适配器转换为明确的 BGR8 或 Gray8 分析缓冲；考虑源色彩空间、范围及显示变换；在 CPU 路径将硬件帧转为受支持的内存图像。对同一 profile 的参考帧和目标帧使用相同规范化规则。统一源显示坐标为源显示方向下的原始像素栅格（不含 GUI 缩放与额外留黑），SAR 等显示比例只参与预览坐标映射；空间分析栅格可独立缩小，必须记录 AnalysisGeometry 并保证模板与目标的空间转换一致（§5.3）。旋转/翻转、裁切或格式变化引发 formatEpoch 变化，重新验证模板与缓存。不能支持的 HDR/色彩或显示变换组合明确标限制，不默默与参考图像混配。

截图取完整原生源显示栅格（经统一方向、像素格式及色彩转换的规范化像素，未经空间分析降采样、窗口缩放、UI 叠加或有损二次编码），生成无损 PNG；不将转换后的 PNG 冒充源压缩码流或高位深 YUV 的逐字节拷贝。精确导出对源视频按所选编码方案转换，不把低分辨率匹配图像当输出视频。

## 5. Game Profile、模板资产与坐标编辑

### 5.1 配置字段及校验

继承概要设计 §5.2 的 schema v1 字段名及含义。以下为拟实现的完整约束；新增元数据/字段仅为当前未发布 schema 的细化，不修改 DEC 或将文档版本当作数据版本。真实阈值、尺度、采样频率等仍受 OP-02/03。

| JSON 路径 | 类型 / 约束 / 缺省 |
|---|---|
| schemaVersion, profileId, revision, name | 整数版本 1；非空稳定 ID；非空不可变 revision；可编辑显示名 |
| referenceSize | 正整数 width/height，默认参考分辨率 |
| templates[] | 有限数组；ID 唯一；自动完整对局分析至少一有效 START 与 END |
| templates[].id/name/eventType/enabled | 非空 ID、名称、START 或 END、布尔 |
| templates[].image/assetHash | 相对 PNG 路径与 SHA-256；内容可共享，修改产生新资产 |
| templates[].referenceFrame | sourceId/源身份、streamIndex、timelineRevision、FrameKey（索引可空）、参考显示尺寸、显示变换；保留来源 |
| templates[].sourceRoiPx | [x,y,w,h] 整数，w,h>0，位于该参考帧；模板 PNG 尺寸与 w,h 一致 |
| templates[].searchRoiNormalized | null/缺省仅在 searchAnchor 同时为空时表示全帧；非空为 [x,y,w,h]，有限、w,h>0，x,y≥0，x+w,y+h≤1；两种 ROI 互斥规则见 §5.3.2 |
| activeRegionNormalized / templates[].searchAnchor / templates[].referenceActiveSize / templates[].scaleBasis | 当前未发布 schema v1 的可选扩展；字段类型、值域、缺省、互斥与参考基准均见 §5.3.2；未指定新增字段时保持既有行为 |
| templates[].method | TM_CCOEFF_NORMED、TM_CCORR_NORMED、TM_SQDIFF_NORMED |
| templates[].preprocess | GRAYSCALE 或 BGR；8 位非负像素 |
| templates[].threshold | 有限；CCOEFF [-1,1]，CCORR/SQDIFF [0,1] |
| templates[].coarseThreshold | 数值或 null/缺省（复用 threshold）；相关类≤精阈值，SQDIFF≥精阈值；同方法合法范围 |
| templates[].scaleMode/scales | FIXED、REFERENCE_SIZE、MULTI_SCALE（拟定字符串）；有限正尺度，去重，最多候选数由资源预算限制 |
| analysis.mode | DENSE 或 COARSE_TO_FINE |
| analysis.coarseHz/refineMarginMs | COARSE_TO_FINE 时正有限频率、非负整数毫秒；DENSE 忽略粗专用参数 |
| analysis.spatial.{dense,coarse,refine} | 各阶段独立，NATIVE（缺省）或 MAX_FIT（至少一个正整数尺寸上限）；完整校验、尺寸及坐标映射见 §5.3.3；运行模式不得隐式修改 |
| temporal.minHits/minDurationMs/maxGapMs | 正整数命中帧数、非负整数毫秒 |
| temporal.minMatchDurationMs/maxMatchDurationMs | null 表示无限制，否则非负整数、min≤max；仅检查不自动丢弃 |
| boundaries.startAnchor/endAnchor | FIRST_HIT 或 LAST_HIT；默认建议 FIRST_HIT，实际按 OP-03 |
| boundaries.startOffsetMs/endOffsetMs | 有符号整数毫秒 |
| boundaries.preRollMs/postRollMs | 非负整数毫秒 |
| extensions | 可选扩展对象，保存未知扩展内容；其他未知顶层/嵌套字段按 schema 校验 |

固定模式用模板原尺寸；参考尺寸模式按目标/参考分辨率比例调整；多尺度模式以参考适配（或配置的固定基准，若未来需要则显式扩展 schema）为基准乘各尺度。当前建议 MULTI_SCALE 使用参考尺寸适配基准，避免额外未定义字段。FIXED、REFERENCE_SIZE 的 scales 仅允许省略或 [1.0]，不会默默忽略额外尺度。具体缺省字段在实现前记录 schema 与测试，不用真实录像未验证的数值做全局默认。

配置加载流程：解析 JSON → 版本检查/迁移 → 字段类型和值域 → ID 与关联 → 路径安全/资产哈希和图像尺寸 → 模板有效性 → 任务级检查。GUI 允许保存尚未配置齐的 profile 草稿并标未就绪；自动分析前强制完成任务级 START/END、ROI 和模板检查，不能把草稿当可执行配置。

示例（仅一个模板的字段片段，不是可直接运行的完整 profile）：

```json
{
  "id": "start-01",
  "name": "开局标识",
  "eventType": "START",
  "enabled": true,
  "image": "templates/start-01.png",
  "sourceRoiPx": [710, 390, 500, 140],
  "searchRoiNormalized": [0.2, 0.2, 0.6, 0.5],
  "method": "TM_CCOEFF_NORMED",
  "preprocess": "GRAYSCALE",
  "threshold": 0.90,
  "coarseThreshold": 0.85,
  "scaleMode": "REFERENCE_SIZE",
  "scales": [1.0]
}
```

资产 hash、来源和参考尺寸应在实际保存时填写。任务启动复制已校验不可变 profile snapshot，记录 canonical content hash（固定序列化顺序、规范数值与资产哈希；不依赖 JSON 对象迭代偶然顺序）。用户编辑不改变正在运行的快照。

### 5.2 GUI ROI 变换及模板缩放

令源显示栅格尺寸 W×H，预览实际内容矩形为 (ox,oy,dw,dh)（客户区设备像素，含 DPI、SAR、等比缩放/留边等映射）。在无旋转且分析图已统一方向时：

    px = (clientX - ox) * W / dw
    py = (clientY - oy) * H / dh

拖动两个角先排序，再裁剪至 [0,W]×[0,H]；左上向下取整，右下向上取整，检查正面积。若有额外 affine/display transform，使用记录的逆变换；不可逆则禁止截图。GUI 显示的框由原始像素重新正向映射，不重复舍入污染原始数据。捕获时绑定当前 FrameKey，不允许视频播放推进导致截图与框选画面不同；进入 ROI 编辑默认冻结当前预览。

搜索 ROI 独立归一化映射：x0=floor(xW)，y0=floor(yH)，x1=ceil((x+w)W)，y1=ceil((y+h)H)，使用有界检查及裁边，宽为 x1-x0、高为 y1-y0。图像处理采用同样半开坐标。

参考分辨率适配：参考尺寸 W0,H0，目标 W,H；比例 ax=W/W0, ay=H/H0。默认仅对 aspect ratio 在预声明容差内的尺寸作近似等比缩放（例如基准取 ax 并校验 ay），不无条件对 HUD 非等比拉伸。FIXED 使用 1；MULTI_SCALE 用基准比例乘候选集合。宽/高按确定的 nearest rounding 取正整数并去重相同尺寸，不能小于 1、越界或超过预算。超出宽高比支持范围的 profile 需提示更换配置/固定尺度；容差待 OP-02，不写死实验结论。缩小/放大的插值（建议 INTER_AREA / INTER_LINEAR）按测试记录，缓存键包含插值与算法版本。

模板与参考截图关联；复制 profile 共享不可变哈希资产而非共享可变文件；编辑模板创建新资产，删除前检查其他 profile/工程快照引用。不能把用户源录像删除、搬移或覆盖。

### 5.3 画幅、锚定 ROI 与空间分析配置（DEC-13）

#### 5.3.1 坐标体系与能力检查

每个输入动态读取 codedWidth/codedHeight、实际解码尺寸、像素格式、stride、SAR、方向/裁切和显示变换，构造 SourceDisplaySize（统一方向的原生显示像素栅格）。以实际解码缓冲为准，正整数宽高不是唯一合法条件：检查 FFmpeg 解码/编码能力、像素格式的子采样/对齐、OpenCV 可处理的尺寸、checked multiplication、资源上限、实际最大缓冲及模板合法性。不得使用分辨率白名单，也不得假定宽高必须为偶数；奇数尺寸和特殊格式由具体编解码器能力决定。必要时使用明确兼容的像素格式/编码组合；不能静默裁边、补边后把不同显示尺寸称为原样输出。

每次 formatEpoch 变化重算有效区域、分析映射、尺度与缓存；无法支持的变化记录实际失败/未知覆盖，不能把它解释为 Miss。不同画幅的识别支持按 profile/变体和实际模板确定，不因源解码成功就宣布识别/导出成功。profile 变体可采用独立配置或同一 profile 多模板并保存其参考尺寸/有效区域；先用可验证适用条件选择启用模板，不凭设备分辨率猜测 HUD 布局。任何自动禁用模板必须有明确配置依据并在任务启动时展示；未授权不减少模板。

#### 5.3.2 有效区域及锚点

可选 schema v1 扩展（旧配置缺省保持原行为）：

| 字段 | 约束与含义 |
|---|---|
| activeRegionNormalized | null/缺省表示源显示全帧；否则 [x,y,w,h] 为源显示栅格归一化矩形，值域及舍入遵循 §5.2；由用户配置，不自动裁除疑似黑边 |
| templates[].referenceActiveSize | 可选参考有效区域尺寸，用于参考尺度基准；缺省为该模板参考显示尺寸 |
| templates[].searchAnchor | null/缺省表示既有 searchRoiNormalized；否则含 xAnchor（LEFT/CENTER/RIGHT）、yAnchor（TOP/CENTER/BOTTOM）、offsetX/Y、width/height、units（NORMALIZED 或 PIXELS）、region（SOURCE 或 ACTIVE） |
| templates[].searchRoiNormalized | 继续相对于完整源显示栅格；与非空 searchAnchor 互斥；二者均 null/缺省时全帧，不能因 activeRegionNormalized 非空而隐式缩小全帧搜索 |
| templates[].scaleBasis | 可选 SOURCE 或 ACTIVE（缺省 SOURCE）；ACTIVE 用参考及目标有效尺寸适配，明确缺失参考信息时拒绝 |

配置解析必须先判断两个搜索 ROI 字段是否非空，再进行坐标换算；显式 null 与缺省的搜索字段具有同等含义。非空字段须通过各自类型和值域校验，不得把非法值当作 null。

| searchRoiNormalized | searchAnchor | 有效搜索区域定义 |
|---|---|---|
| 非空 | null/缺省 | 源显示栅格上的归一化矩形 |
| null/缺省 | 非空 | 根据 anchor 的 region、units、锚点、偏移和大小求解的矩形 |
| null/缺省 | null/缺省 | 完整源显示栅格；即使 activeRegionNormalized 非空也不自动缩小 |
| 非空 | 非空 | InvalidConfig；指出冲突字段，拒绝分析，不自行设定优先级 |

activeRegionNormalized 仅在明确选择 ACTIVE region/scaleBasis 时参与相应计算；它不是默认裁剪操作。旧配置没有新增字段时保持原行为。试匹配应展示选用的 ROI 定义及映射后源坐标。以上四种组合纳入专项 S03/S05 和 PT-02，自测关联 AT-N11/N13、AT-F05/F19。

锚点公式：选定区域 R=(x0,y0,W,H)。令 a_x、a_y 由 LEFT/TOP=0、CENTER=1/2、RIGHT/BOTTOM=1 表示。若 NORMALIZED，则 dx=offsetX×W、dy=offsetY×H、w=width×W、h=height×H；若 PIXELS 则直接用源显示像素。矩形左上角为 (x0+a_x(W-w)+dx, y0+a_y(H-h)+dy)。对左右边界分别 floor/ceil，限制于区域并记录裁剪；完全越界、零面积或模板无法容纳时返回明确 InvalidConfig/Unsupported，部分裁边需在试匹配及任务计划显示。偏移可带符号，宽高必须正且有限；归一化尺寸建议不超过 1，像素尺寸受预算限制。已有 ROI 的定义不随有效区域自动改变。

FIXED 在源显示坐标中保持模板原像素尺寸；REFERENCE_SIZE 按选定 SOURCE/ACTIVE 参考比例近似等比；MULTI_SCALE 在对应基准上乘有限尺度集合，不能无条件各轴拉伸 HUD。宽高比差异超过事先校验的容差时，提示使用 FIXED、独立适配的变体、有效区域或重新配置；已验证的超宽/竖屏布局可按锚定 ROI 匹配。实际 profile 参数待 OP-02，不做“任意模板适配任意画幅”的承诺。

#### 5.3.3 原生及空间降采样

在 GameProfile 的 analysis.spatial 中定义 dense、coarse、refine 三个独立阶段配置（概要设计 §5.2/5.3）。每个项如下：

```json
{
  "dense": {"mode": "NATIVE", "maxWidth": null, "maxHeight": null},
  "coarse": {"mode": "MAX_FIT", "maxWidth": 1280, "maxHeight": 720},
  "refine": {"mode": "NATIVE", "maxWidth": null, "maxHeight": null}
}
```

这只是待验证的空间/时间组合示例，不是默认或已校准的配置。缺省整个 spatial 或某个阶段均为 NATIVE；NATIVE 要求 maxWidth/Height 缺省或 null；MAX_FIT 至少一个正整数上限，另一可空，保持源长宽比，不放大。对源完整显示栅格 W×H，计算 s=min(1, maxWidth/W（若给出）, maxHeight/H（若给出）)，输出 Wa=max(1,floor(W×s))、Ha=max(1,floor(H×s))，用受检有理数取整避免超上限。记录实际 sx=Wa/W、sy=Ha/H；因整数舍入两者可略不同，严禁以理想 s 代替实际映射。若实际尺寸无法容纳有效模板或精度不达标，不把低分辨率结果当作真实阴性。

建议基线先统一分析栅格后从中取映射 ROI；ROI 优先裁剪的优化必须采用一致的采样网格与必要插值边界/halo，或作为独立经验证的方案，不能因裁剪重置采样相位而悄然改变响应。按原生模板的合法源尺度先确定目标源像素尺寸，再按相同 sx/sy 转到分析栅格，记录插值/舍入；源模板资产不修改。ROI 边界按实际比例 floor/ceil 后取半开区域；分析坐标的最佳框 [xa,ya,xa+wa,ya+ha) 加上裁剪偏移，再逆映射到源显示坐标（left/top floor，right/bottom ceil，裁至合法源范围）。同时保存原始分析框、实际比例、舍入与置信/定位量化，不宣称低分辨率空间框逐像素精确。识别 FrameKey、PTS、帧号始终源媒体标识，不因空间缩小或预览而改变。

举例：3840×2160 源、MAX_FIT 1280×720，分析栅格为 1280×720，实际比例均为 1/3；若源搜索框 [300,600)×[90,390)，映射为 [100,200)×[30,130)，其逆映射回原范围；非整除边界要依半开舍入记录量化误差。目标视频尺寸和源模板尺度适配是不同步骤。精确导出不使用这些图像，而读取源视频的选定显示帧。

DENSE 仅使用 dense 空间设置与 threshold；COARSE_TO_FINE 的粗阶段使用 coarse 空间设置及 coarseThreshold（缺省复用 threshold），精阶段使用 refine 空间设置及 threshold。原生 DENSE CPU 是识别对照；可选低分辨率 DENSE/粗/精模式、不同 ROI 或阈值须按 OP-02/08 的独立样本验证，用户确认实际适用配置后才使用。原生及降采样阈值不能默认等价，若不同空间配置需不同阈值则保存独立 profile/变体或以后正式扩展 schema；本版仍沿用每模板 threshold/coarseThreshold，不自动调整。原始分辨率截图及 native 重新分析始终可用（受合法媒体与资源条件限制）。

## 6. OpenCV 模板匹配实现细节

### 6.1 预处理、缓存及算法公式

`OpenCvTemplateMatcher` 负责 CPU 路径。PreparedTemplate 每种合法目标格式及尺度缓存预处理后的 T、尺寸、归一化所需统计量与方法。缓存键包括 profile revision、asset hash、目标 formatEpoch/尺寸、预处理、尺度、插值、方法、后端。限制缓存字节数，按任务或 LRU 清理；worker 不修改共享模板。

BGR/GRAY 使用 cv::cvtColor 或已统一的同义转换；不得仅模板做灰度化而目标保留不同通道。图像为 CV_8U，通道一致；模板匹配 response 为浮点矩阵。设 T(i,j,c) 为模板，I(x+i,y+j,c) 为目标块；每通道均值分别为 μT,c、μI,c，求和覆盖模板区域及通道。候选方法：

    CCOEFF_NORMED = sum((T-μT)(I-μI)) / sqrt(sum((T-μT)^2)*sum((I-μI)^2))
    CCORR_NORMED  = sum(T*I) / sqrt(sum(T^2)*sum(I^2))
    SQDIFF_NORMED = sum((T-I)^2) / sqrt(sum(T^2)*sum(I^2))

公式说明方向与退化条件，实际得分以锁定 OpenCV 版本 cv::matchTemplate 的归一化/截断数值约定为准，特别是 SQDIFF_NORMED 的库响应值域 [0,1]；不自行替换为不同识别算法。相关类最大值为最优，SQDIFF 最小值为最优。

### 6.2 有效候选及数值退化

不能仅用 cv::minMaxLoc 的返回值判断有效性，某些零方差或零能量情况下库可能返回有限但无判别意义的分数。实现独立的有效性检查：

- 每尺度先检查模板尺寸、类型、模板方差/能量及有限统计量。CCOEFF 需要中心化平方和足够大，CCORR/SQDIFF 需要非零能量。低纹理（即使非零能量）给出质量警告；按方法判断是否禁止执行，不能默默把低纹理分数当置信概率。
- 对目标 ROI 每通道建立积分图 sum 与 sumSq（cv::integral 或等效可靠累加，采用足够精度/范围）；对任意模板尺寸候选块以四角差得到 S、Q，中心化平方和为 Q-S²/N。浮点舍入造成的小负值可按事先锁定误差处理，显著负值、溢出或非有限值无效。按方法检查目标块分母所需能量/方差。
- 数值下限以每像素能量或方差的明确单位表示，P2 用夹具确定 epsilon 及参考计算容差（AT-F06、OP-08），区分数学退化与可配置低纹理警告。常量 CCOEFF 模板、零能量候选必测；不同方法的退化条件不混淆。
- response 中非有限/不在方法可接受数值范围（允许预声明舍入容差）的候选无效。若一部分候选无效，先排除这些位置再求合法极值；可以在响应图上使用合法位置掩码或显式扫描，不把掩码传给当前不支持的 matchTemplate 方法。有效位置掩码与模板 mask 是两回事，首版不实现模板 mask。
- 静态配置本身非法（无合法参考 ROI、无合法尺度等）返回 InvalidConfig/InvalidArgument；合法目标格式下所有响应退化/非法才返回 InvalidCandidate。运行时目标尺寸改变导致无合法匹配位置时记录格式/ROI 不兼容诊断，不能作为正常未命中；按前置条件错误处理或将该模板/帧标 Failed 并保持覆盖未知。

`match(frame, template, phase)` 伪代码：

```text
check immutable identities, frame format and ROI
effective_threshold = coarseThreshold if phase==Coarse and present
                      else threshold
best = none
for each valid distinct scaled template in deterministic order:
    check stop; prepare/search crop
    response = cv::matchTemplate(search, template, method)
    determine valid response positions (variance/energy/finite)
    take valid max (correlation) or min (SQDIFF)
    compare with best, using stable tie-break (scale order, y, x)
if no legal candidate positions due to invalid preconditions:
    return corresponding error
if candidates evaluated but none valid:
    return FrameDetection(InvalidCandidate, reason, score=null, bbox=null)
score,bbox,scale = best mapped back to full display frame
hit = score >= effective_threshold for correlation
      score <= effective_threshold for SQDIFF
return FrameDetection(Hit or Miss, score, bbox, scale, method, phase)
```

同一模板跨尺度按原方法比较；同分时确定性取尺度顺序、y、x 字典序，避免线程完成顺序改变输出。不同模板的分数不作全局排名裁决。正常 Miss 保留有效最佳得分、框、尺度，未命中不是异常。候选数、响应图尺寸 (ROI_w-template_w+1)×(ROI_h-template_h+1) 和积分图字节数须检查预算。禁止因为性能压力静默减小搜索范围、分辨率或尺度数量。

### 6.3 多模板、试匹配及 GPU 接口

每帧按启用模板顺序产生一个结果。多个模板共享预处理图像、同一区域积分图及尺寸缓存，但各自阈值和证据保留。UI 可显示某模板的最高响应、合法/非法候选数量、匹配框、阈值、方向、是否命中及警告；短区间试匹配走同一 CPU 算法，不改变正式分析结果或 profile，保存操作才建立新 revision。

可选 GPU 实现 `ITemplateMatcher` 的同一行为契约。OpenCV CUDA 的具体方法、类型、内存及掩码支持按锁定版本实际验证；若无法完成有效性检查或保持数值语义，按 §12.4 的开关及回退许可选择等价 CPU 路径，否则明确失败。GPU 结果在阈值附近使用锁定的数值容差和明确策略（建议临界值 CPU 重算），不能用不同方向/阈值生成不一致的业务判定。后端失败记录任务/帧/原因；获准的等价 CPU 重试为同一逻辑检测记录，不产生重复命中。GPU 匹配与硬件解码/编码能力独立。

### 6.4 低开销匹配、分块与缓存复用

优先减少已授权搜索区域、共享同一 phase/formatEpoch 的灰度或 BGR 转换、按模板/尺度复用缓存及工作区；不能为降低资源自动将 BGR 改为 GRAY、删尺度、缩 ROI、跳帧或改阈值。预处理及响应工作区尽量按需分配、释放或限额 LRU；积分图可按搜索区域、通道、方法和帧共享，只为需要的统计量计算。CCOEFF 需要 sum/sumSq，CCORR/SQDIFF 仅需要能量；采用经过溢出/数值验证的存储精度。多模板串行复用响应图优先于无界并行，记录实际分配字节而非仅以 W×H 估计。

对 W×H、模板 w×h 的合法搜索栅格，响应元素数 R=(W-w+1)(H-h+1)，response 约 4R 字节；两张 64 位单通道积分图约 16(W+1)(H+1) 字节（多通道乘实际通道数，方法不同可减少）。例如 4K 灰度全帧、很小模板：图像约 7.91 MiB，响应图上界约 31.64 MiB，两张积分图约 126.66 MiB，合计约 166 MiB，仅是理论像素/工作区估算，不含 stride、OpenCV/FFmpeg、并发与驱动。640/720p 或小 ROI 实测收益不能由该公式直接推断。

当单张响应图/积分图超工作区预算时，考虑按候选位置分块而非改变搜索空间。令输出候选网格 [0,W-w+1)×[0,H-h+1)，将其分割为互不重叠矩形 [x0,x1)×[y0,y1)。输入块覆盖 [x0,x1+w-1)×[y0,y1+h-1)，含模板所需右下 halo；局部 matchTemplate 得到恰好该候选块的响应，局部有效性检查和坐标映射与全局一致。跨块按原方法的分数比较及稳定 scale/y/x tie-break 求全局合法极值，每个候选只评估一次。处理块可逐个释放复用内存；边缘、奇数尺寸、退化候选及跨块模板必须测试。库内部算法/积分图舍入可能因块大小产生差异，按锁定容差比较分数、极值、阈值判定；未经等价验证不自动替换原生基线。无法满足预算或等价性时排队/减并发/明确 ResourceExhausted，不缩搜索范围。

PreparedTemplate 缓存键追加 phase、AnalysisGeometry、active region、实际整数尺寸、采样/插值、tile algorithm revision（如启用）及 profile 适用变体。匹配统计增加 response 候选数、合法/非法数、tile count、实际工作区峰值、转换/上传/下载成本。分块、缓存复用、CPU SIMD 优化和 GPU 后端比较必须以同一任务的准确性门槛及端到端测量为前提。

## 7. 检测流水线与粗细两阶段算法

### 7.1 统一证据、覆盖与序列

每分析任务分配 analysisId，绑定媒体身份、profile revision 和参数。对每个解码显示帧分配顺序 scanSequence（每扫描会话独立），全局关联依赖可靠 FrameKey。输出以帧为单位的 FrameBatchResult，含所有启用模板检测结果、phase、覆盖及统计。未采样仅记录 index/coverage，不造 Miss；部分模板失败时其他有效证据可保留，类别级是否能判断阴性见 §8。粗检测、精检测原始记录均可追溯，最终事件仅取 Dense 或 Refine 证据。

生产者—消费者流程：

```text
media reader -> bounded FrameWork queue -> N match workers
 -> bounded FrameBatchResult queue -> ordered collector -> evidence writer
```

collector 按 scanSequence 重排，只有所有更早序列都有结果/失败占位才提交下一项。使用限制 outstanding 的信用窗口，避免一个慢帧造成无界乱序缓存；信用在 collector 提交/归档后释放。取消时发终态并清理 outstanding，不等待不存在的序列。所有帧像素只在有界队列和 worker 缓冲存活；索引、覆盖与匹配证据可流式落盘。

### 7.2 DENSE

顺序解码选定流，每个成功显示帧以 threshold 对所有模板匹配；记录所有 Hit/Miss/InvalidCandidate/Failed、显示帧与覆盖，随后按 §8 进行时序分析。配置或媒体错误阻止启动；不可恢复解码错误终止当前任务并标 Partial；可定位的局部失效必须记录实际影响区间及未知覆盖，不宣称完整逐帧阴性。无匹配且全覆盖属于正常空结果；没有有效覆盖与空结果区分。

### 7.3 COARSE_TO_FINE

步骤一：完整顺序解码（首版 CPU 基线，不为抽样而任意跳过帧间依赖），建立索引及覆盖。令采样周期 Δ=1/coarseHz、目标时刻 τ_j=t_first+jΔ，j 为整数。在按时间排序且可靠的显示帧上选取首个 t_i≥τ_j 的帧；该帧跨越多个采样点时只匹配一次并将 j 前进至第一个大于 t_i 的目标时刻。计算用有理数或检查溢出的等价整数比较，不累计 double。无可靠时序时不能默认为时间抽样成功；提示用 DENSE 或标部分覆盖。

步骤二：粗阶段每模板使用 coarseThreshold（缺省/空复用 threshold）。对任意粗 Hit 建立候选窗口，不要求满足精阶段 minHits，以免单个采样点发现的短模式被过滤。连续粗候选可按采样间隔归并，但不能跨未知的长时段推断连续显示。每个粗命中对应至少包含该帧的窗口；向两侧扩张 refineMarginMs，并尽量包含前后实际采样邻居以获得边界证据。裁至可靠媒体范围，按半开区间排序，合并相交/相邻窗口，保留触发模板及采样证据。无粗命中时报告无候选与实际粗覆盖，不把未抽样帧声明为无事件。

步骤三：对窗口从之前可解码位置 seek 并向前解码；利用完整粗扫描索引确认全局 FrameKey。在窗口内每帧以 threshold 匹配全部启用模板，而非只匹配触发模板。使用区间集合记录已精检帧，扩张/窗口合并时仅增加未处理部分；局部 seek 无法可靠对齐则回退更早锚点或从头解码，不猜索引。

步骤四：迭代扩张。若窗口边缘仍有命中、未能确定某类别边界，或只观察到短于 maxGapMs 的阴性区间，向该侧扩张至获得足够可验证的无命中证据、到达可靠媒体边界或触及资源/取消上限；新窗口与已有窗口合并，防止反复扫描。若边界仍未知，保留 uncertain 标记，不伪造首次/末次出现时刻。边界扩张的停止条件应与 §8 去抖语义一致。未知帧不是阴性，不能用于证明已超过允许的中断。

步骤五：合并 Refine 证据，以源显示顺序整理；若同一帧被重复分析，仅一个有效终态参与事件推断，其余保留诊断。未精检范围保持 Unknown；若全媒体未精检，不输出虚假的零误检结论。任何自动识别都受抽样漏检限制：未被粗采样捕获的模式可能完全没有候选，扩张不能保证找回；GUI 显示抽样策略、匹配次数、精检覆盖、风险及 DENSE 重分析入口。

```text
coarse = scan_sampled_frames(source, profile)
windows = union(expand_windows(each coarse hit))
while pending windows:
    refine next uncovered window using dense match
    update covered intervals and per-category boundary evidence
    enqueue uncovered extensions if boundary uncertain and budget allows
events = build_events(ordered_refine_evidence, coverage)
```

性能记录 coarse 解码帧数、实际匹配帧/模板次数、局部 seek 次数、精解码帧数（含预滚）、精匹配次数、覆盖区间、重复消除数、耗时。不能将推理次数减少等同于解码耗时同比减少。

## 8. 时序分析、事件确认与对局配对

### 8.1 类别级证据及时间区间

对一帧和类别 START/END 分别聚合启用模板：
- 若任一有效模板 Hit，类别 Hit，保留全部 Hit 和其他模板记录。
- 若该类别所有启用模板均有有效 Miss，类别 Miss。
- 若无 Hit 且至少一模板未匹配、退化或失败，类别 Unknown；不得将 Unknown 当正常阴性。粗阶段结果仅用于候选生成，不用于最终事件确认。

帧持续时间/下一帧边界有可靠值时使用半开覆盖段。候选事件的 firstHit 和 lastHit 都是实际观察到的命中帧，不因中断容忍而把 Miss 帧改为 Hit。模式区间的 endBoundary 表示末次命中帧之后可验证的边界，可能未知；它不同于 LAST_HIT 锚点，也不同于状态机确认发生的处理时刻。

### 8.2 去抖与同类归并

分别对 START/END 运行 EventBuilder；维护 open interval、first/last hit、distinct hit frame count、per-template best、连续阴性证据及未知覆盖。建议采用下列确定性保守规则（OP-03 尚未锁定真实参数）：

```text
for each category evidence in display order:
    Hit:
        if no open interval: start new interval
        else if gap has verified coverage and negative duration <= maxGap:
            merge hit into open interval
        else if immediately contiguous to last hit and no Unknown gap:
            merge hit as observed evidence; mark time uncertain if unverified
        else:
            finalize previous (uncertain if gap not fully observed)
            start new interval
        increment distinct frame count once; preserve all template evidence
    Miss:
        if open: extend verified miss duration
        if verified negative duration > maxGap: finalize interval
    Unknown or uncovered gap:
        mark affected boundary uncertain
        finalize open interval conservatively; mark next boundary uncertain
        do not treat as miss
EOF:
    finalize remaining intervals with EOF/coverage quality
```

negative duration 指末次命中帧结束后、下一次命中开始前的已验证连续 Miss 帧覆盖时间之和（即无缝时的时长）；不是命中时间差直接替代间隙，也不是处理线程墙钟时间。相邻命中若无可靠时间可保留按显示顺序的证据，但有时间约束时不能宣称其满足，事件边界标不可靠。Unknown 硬分隔策略只影响可确认性，不删除命中；粗检测窗口外部未知覆盖尤其要保留。若一侧在精窗口边缘未观测到足够阴性，应先按 §7.3 扩张，不能先当已结束。

去抖边界判定表（maxGap = maxGapMs × 1/1000 s，按有理数比较）：

| 两次同类 Hit 之间的观测 | 是否归并 | 边界及确认 |
|---|---|---|
| 相邻且连续的有效 Hit，无间隔 | 归并 | 不增加阴性时长；时间不可验证时保留证据但标时间不可靠 |
| 间隙完整观测为 Miss，时长小于 maxGap | 归并 | Miss 保留为阴性，不计入命中帧数 |
| 间隙完整观测为 Miss，时长等于 maxGap | 归并 | 等号属于允许范围；仅在已证实超过阈值时结束前一模式区间 |
| 间隙完整观测为 Miss，时长大于 maxGap | 不归并 | 结束前一区间，下一 Hit 建立新候选；保留两者证据 |
| 间隙包含 Unknown、未精检、失效帧，或时间长度不可验证 | 不据此自动归并 | 先按 §7.3 尝试扩张精检覆盖；仍无法确认时保守分隔，前一末边界及后一首边界受影响并标待复核；不视为 Miss，也不虚报超过 maxGap |
| 到达真实 EOF | 结束开放区间 | 保留已观测首末 Hit；只有可信 EndOfMedia 才记录可靠末边界 |

maxGapMs=0 时，相邻有效 Hit 仍可归并；任何已验证的正时长 Miss 间隙均分隔。表中 Miss 时长指完整覆盖的连续阴性段而非帧数或墙钟时间。具体游戏参数待 OP-03 验证；本表为当前保守实现设计，未关闭 OP。

候选确认：distinctHitCount≥minHits 且 hit span（firstHit 起点至 lastHit 之后可靠边界）≥minDurationMs，二者同时满足；minDurationMs=0 时不要求非零已知时长，但可靠锚点仍必要。容许的短 Miss 间隙可以位于 span 内；不计为 hit 数。若不满足则保留 Rejected/Unconfirmed 区间证据及原因，不生成自动确认事件；未知时间/边界不能满足无法验证的约束，输出待复核候选。多模板同帧不重复计 minHits；同类不同模板相邻且满足间隙规则可归并，峰值按模板单独保存。

### 8.3 事件锚点、冲突与确认

GameEvent.anchorFrame 由 FIRST_HIT 或 LAST_HIT 选取对应的实际 FrameKey，不能使用检测线程完成时间、最后一个采样点或确认时刻代替。配置偏移不写回事件锚点。EventSet 包含 confirmed、unconfirmed/ambiguous 候选及冲突关系。

若 START 与 END 同一帧同时 Hit、两类别模式区间重叠或时间顺序不可可靠判定，标记冲突；不依据跨模板得分选胜者。通过按时间排序的 sweep 查找重叠组，保留事件 ID 和冲突范围。仅无冲突且满足确认规则的事件进入自动配对；冲突事件不静默丢弃：在有序处理流中插入 ConflictMarker，关联所有受影响的开放/相邻候选，并将其 ReviewStatus 设为 NeedsReview。冲突不得让状态机跨过可疑事件继续生成看似可靠的区间。时间顺序无法确定时优先保留人工候选，不作自动猜测。具体游戏是否存在合理同时显示开始/结局的情况待 OP-03；首版按冲突处理。

### 8.4 MatchPairer 状态机

输入为同一 sourceId、analysisId、timelineRevision 的按可靠显示时间/顺序排列的事件和冲突标记。状态 WaitingStart / InGame(openStart, tainted)。处理规则严格对应概要设计 §8.2：

```text
state = WaitingStart
for ordered item:
    if ConflictMarker or unorderable item:
        record Ambiguous candidate/evidence
        mark affected open and adjacent candidates NeedsReview
        do not silently consume/assign conflicting event
        continue
    if item is unconfirmed:
        preserve and flag possibly affected candidates; do not auto-pair it
        continue
    if state == WaitingStart:
        if START: open(item); state = InGame
        else: emit MissingStart(item), NeedsReview
    else:
        if START:
            emit MissingEnd(openStart), NeedsReview, repeated-start conflict
            open(item, tainted=true)
        else if END and strictly later than openStart:
            emit candidate(openStart,item) with conflict/coverage diagnostics
            state = WaitingStart
        else:
            emit Ambiguous; retain open evidence and mark tainted
if state == InGame:
    emit MissingEnd(openStart), NeedsReview
validate duration and overlap; keep all evidence
```

若有影响对局配对的解码错误、无可靠时间或确认冲突，不自动放行受影响候选；粗采样未覆盖本身是该模式固有风险，不等同于已知错误，但输出必须明示覆盖和潜在漏检。对于无法证明无漏局的情况不宣称完整覆盖；已确认且无已知冲突的完整区间仍可按用户选择自动导出，否则粗细模式会失去正常工作能力。对局原始状态与 ReviewStatus 分离：MissingStart/MissingEnd 可由用户补边界后保留原始来源；若任一必需条件未解决仍不可导出。异常时长只标警告/待复核，不删除；多个源从不互配。

### 8.5 边界解析与例子

`BoundaryResolver` 从确认事件、锚点规则和用户配置计算：

    millisecond = exact rational duration (1, 1000) seconds
    requestStart = startAnchorTime + startOffsetMs * millisecond
                                   - preRollMs * millisecond
    requestEnd   = endAnchorTime   + endOffsetMs   * millisecond
                                   + postRollMs  * millisecond

millisecond 为精确有理数时长，不是 double 常量；start/endOffsetMs 是有符号整数，pre/postRollMs 为非负整数。实现应将整数毫秒与时间基 1/1000 一起表示，使用带溢出检查的有理数加减/比较（见 §4.2），不能先执行整数除法截断，也不能经浮点秒数取整。若必须换算到固定 ticks 时间基，保留原始精确请求，按预先声明的舍入方向或等价有理数比较完成边界查找，不能在查找前因舍入而选择错误的显示帧。无法无损表示且无安全等价比较时返回明确错误，不伪造精确边界。

先在精确有理数时间轴上算出原请求；裁到可验证的媒体显示范围（记录裁剪），开始/结束均建议取首个 t_i≥request 的显示帧开始，其中 end 对应排除边界。请求落在媒体结束时使用已验证 EndOfMedia；边界不可靠则 NeedsReview/TimestampUnreliable。人工直接选 startFrame 与「包含的末帧」时，后者转换为下一显示帧或 EndOfMedia，UI 提示末帧不等于 end 边界。保存原始锚点、偏移计算后的时间、裁剪后请求、最终帧边界和误差；禁止为 VFR 用 FPS 推算。

AT-F21：25 fps CFR，帧 0 位于 0s，s=2s、e=6s、offset=0、pre=1s、post=1s，得到 [1s,7s)，对应 [25,175)，包含帧 25 至 174（150 帧）。若用户要求包含帧 175，结束边界应为下一帧 176 的时间或经确认 EOF。此公式示例不应用于任意 VFR。

对全部候选按 start/end 排序检查区间交叠：半开区间 end==next.start 不算重叠；存在交集时记录双方 ID（可用 sweep + active set）。扩展前和扩展后分别检查，用户可修正边界或明确裁决是否允许重复内容；不得默默截短、合并或删除。自动导出资格由 §9 判定。

## 9. 剪辑编辑、复核与工程修订

### 9.1 编辑命令

`ClipEditor` 接受 AddInterval、Remove/ExcludeInterval、SetStartBoundary、SetEndBoundary、SetBoundaryPair、RePairEvents、ResolveMissingBoundary、ResolveConflict、ConfirmStreamPolicy、SetExportEnabled 等命令（枚举拟定）。命令包含 projectId、analysisId、matchId、expectedRevision、旧值校验及操作内容。应用层串行执行；若 revision 不符返回 Conflict，提示重新载入，不覆盖其他修改。添加区间允许无原始事件但保存 Manual 来源；删除从当前候选视图移除/排除，原检测记录不变。

编辑应用顺序：读取当前不可变快照 → 校验命令与身份 → 生成新 candidate revision → 重新校验半开边界、时长、冲突、重叠、源范围 → 写入编辑记录并发布新快照。错误不修改历史。跨对局重新配对为一个事务，受影响候选整体检查。

undo/redo 使用命令前后最小状态快照或可逆命令记录，保留涉及多候选的一致性；新的编辑清空当前 redo 分支的活动入口，但旧审计证据不必删除。撤销/重做产生新的当前 revision 引用（不复用旧 revision 冒充最新），导出计划失效。分析重跑新 analysisId；不自动将旧手工边界贴到新候选，UI 允许比较、人工复制/重新关联并记录来源。

### 9.2 导出资格与裁决

可导出需要：源身份与 timelineRevision 匹配、start/end 均可靠且严格有序、未 Excluded、用户启用、无未解决冲突/重叠、媒体流策略确认齐全、目标路径合法。完整无冲突的自动候选可为 AutoConfirmed；不完整、歧义、异常时长或重叠需明确补边界/裁决并 UserConfirmed，原始 MatchStatus 和诊断保留。若裁决后区间仍无效则不能确认成功。批量自动导出跳过并列出待复核项，不默认补到文件首尾。若用户主动允许某两个重叠区间重复内容，应记录该裁决的具体候选 revision，后续编辑失效并重新检查。

## 10. FFmpeg 视频导出详细流程

### 10.1 计划、预检及 streamPolicy

`IVideoExporter::plan` 不写输出，检查源媒体身份、边界、当前 revision、容器和编解码器能力、路径冲突与所有流策略。快速/精确必须分别计划。默认输出容器及参数仍为 OP-05（MP4/H.264/AAC 是候选，不强制某 FFmpeg 构建具有指定编码器）；实际输出能力通过 avformat_alloc_output_context2 等、编码器查询和实际配置检查确认。不可支持的计划返回 Unsupported 或 NeedsReview，不自动由 FastCopy 转 Precise。

每个输入流独立 StreamPolicyEntry：sourceStreamIndex、mediaType、selected、disposition(COPY/ENCODE/EXCLUDE/UNSUPPORTED)、targetCodec（可空）、reason、requiresConfirmation、confirmed、outputStreamIndex（执行后）。主视频快速 COPY、精确 ENCODE；所选全部常规音轨快速兼容时 COPY、精确 ENCODE；未选音轨排除并记录；字幕、附加视频/封面、附件、数据流、章节首版建议排除且明确确认；未知流不静默忽略。章节虽不属于 AVStream，也在容器元数据策略单独记录。流语言、标题、默认标志与色彩/旋转/SAR 等按兼容语义保留或重建，不能将已应用的旋转再写入导致二次旋转。该策略属于概要设计已有建议，最终确认及兼容范围仍在 OP-05。

ExportPlan 保存 requested/selected boundaries、预计实际边界、预计偏差和依据、流映射计划、编码设置、源身份、revision 与确认签名；执行前重验所有条件和输出路径。计划不能被 UI 修改后继续沿用。每个 ClipRequest 独立输出，不合并不同对局。

### 10.2 FastCopy：随机访问点与包选择

快速路径目标为不重编码，不承诺任意帧精确。建议先实现保守的、可验证的随机访问边界策略：开始取不晚于请求起点的可独立解码随机访问点；结束优先使用不早于请求结束且可形成完整安全包范围的边界，允许保留多余内容并明示偏差。具体对齐方向及允许偏差待 OP-04；若任何方向不能满足用户裁决或容器/编码器限制，应拒绝快速计划并提供精确模式选择。

`AV_PKT_FLAG_KEY`、I 帧或容器索引只是候选，不自动证明开放 GOP/CRA/跨 GOP 依赖安全。首版仅对已验证的编解码器、封装及可独立解码 GOP 支持快速模式；以可解析的随机访问属性（如受支持 H.264 流中经验证的 IDR 与必要参数集）、依赖分析和边界附近解码试验等证据建立支持范围。不能证明安全的编码或开放 GOP 组合标 Unsupported，不猜测 B 帧依赖，也不只按 packet.pts 在 [start,end) 过滤。开始/结束选取需保证保留显示帧需要的全部压缩包，并在解码顺序上形成安全的可复制范围；存在前导图像/后续参考、缺参数集、时间戳异常或无法确定排除边界时不宣称可精确或安全复制。

快速路径伪代码：

```text
probe input and selected streams
locate candidate safe video access boundary A and safe end boundary B
inspect packet sequence around boundaries and validate independent decodability
choose video packets in valid decode-order range (preserve dependencies)
choose each selected audio stream's compatible whole packets covering intended
    actual video time interval, honoring original offsets
derive one common output origin and predicted per-stream boundaries
prepare output streams, container/bitstream filters, metadata
write header; read source in demux order and select planned packets
map stream indexes; rescale PTS/DTS/duration with common origin
write via av_interleaved_write_frame; flush BSF if used; write trailer
verify temp output; commit if allowed
```

音频快速复制只能在完整包及 codec priming/容器语义允许的边界进行，可能略超视频区间；每流显示实际时间及偏差，保持原相对同步，若超 OP-05 容差或无法安全处理则拒绝或等待用户确认受支持的方案。不将每条音轨分别归零。输出起点共同平移（必要时整段统一处理负 DTS/封装 edit list），不能将每个负 PTS/DTS 独立 clamp 到零。用 avcodec_parameters_copy 创建参数，必要时 av_bsf_* 适配 bitstream；写头后取得实际输出流 time_base；av_packet_rescale_ts 及统一原点换算须保留 PTS/DTS 相对关系、duration 与有效单调 DTS，不把 DTS=PTS 强行修复。无可靠时间戳或复用约束冲突应失败。av_interleaved_write_frame 等的包所有权按锁定 API 契约处理，不重复释放。

### 10.3 Precise：视频显示帧裁剪和重编码

```mermaid
flowchart TD
    A["重验 ExportPlan 与源身份"] --> B["初始化输入/输出及所选编码器"]
    B --> C["从目标之前可解码位置读取"]
    C --> D["视频解码 / 选择显示帧"]
    C --> E["各音轨解码 / 样本裁剪"]
    D --> F["转换像素 / 视频编码"]
    E --> G["重采样 / FIFO / 音频编码"]
    F --> H["统一原点、封装与交错写包"]
    G --> H
    H --> I["flush / trailer / close"]
    I --> J["独立输出验证"]
    J --> K["无覆盖提交或明确失败"]
```

定义最终选定边界为 S 和 E（统一媒体时间上的可靠半开边界）。视频按可验证的 FrameKey/displayIndex 范围选择，PTS 用于交叉校验及输出时间，不能用简单的包时间过滤代替显示帧选择。开始前 seek 至更早可解码点，刷新并解码；为正确输出 B 帧，必须读取足够的后续参考/解码延迟，直到能确认目标末帧已经输出和排除边界；必要时继续读或完整解码，不能看到某个压缩包 PTS≥E 就停止。

初始化选定视频编码器（查询所支持 pixel format、尺寸、time_base、参数）；以实际选定显示帧间隔为依据选择足够精细的编码 time_base，保留 VFR；avg_frame_rate 等只是提示。视频像素转换使用源画面质量路径。输出帧时间相对于统一剪辑原点 S：t'_i=t_i-S，再换算到编码器 time_base。检测舍入导致相邻帧 PTS 合并或不可支持时间轴；在不损害语义时选择更细 time_base，否则返回 TimestampUnreliable/Unsupported，不补帧/丢帧假装精确。持续时间与最后一帧结束按可靠源边界映射；编码/容器支持情况必须实测。若用户另行选择受控格式转换，应显式说明不属于原帧保持模式。

每个被选显示帧记录源 FrameKey、预期相对 PTS、提交给 encoder 的 PTS 与计数。编码循环与解码类似：avcodec_send_frame 遇 EAGAIN 先 receive_packet、再重试同一帧；接受后及时 receive_packet；真实结束时送 NULL flush，直到 encoder EOF；每个输出包按编码器与封装实际 time_base 转换，保留编码器产生的重排序 DTS。输出 header、codec parameters、global header、色彩信息、SAR/rotation 等按实际 codec/container 要求设置；不把源压缩流 extradata 直接冒充新编码器参数。

### 10.4 精确音频裁剪及同步

每个已选音轨独立 AudioPipeline：decoder → 源样本时间定位 → trim → resampler（libswresample）→ AVAudioFifo 或等效缓冲 → encoder → mux。多音轨共享 S、E，不单独归零。需从足够早的音频可解码位置开始，保留 codec priming、skip samples、encoder delay、padding 的语义；有缺失时间戳或不支持的 edit list/延迟组合，明确限制支持，不能估算成已同步。

对于时间 a 的一个有效解码音频块、采样率 f_s、实际样本数 N，样本 j 的开始时间 a+j/f_s。按样本开始时间属于 [S,E) 的约定：

    j0 = clamp(ceil((S-a)*f_s), 0, N)
    j1 = clamp(ceil((E-a)*f_s), 0, N)

仅保留 j∈[j0,j1)，j1≤j0 则跳过。计算使用有理数及受检的 ceiling 换算。a 和 N 必须基于实际解码时间与已处理的 skip/priming 信息，不能重复剔除同一延迟。处理平面/交错音频布局、声道布局与格式；FFmpeg 具体 API 以锁定版本为准。

裁剪后使用 swr_convert 等重采样，按 swr_get_delay 和输出样本计数分配缓冲；编码前将样本块放入 FIFO，按 codec frame_size 或可变帧长能力提交。每个输出音轨记录相对于共同 S 的首个实际样本起点与持续样本数，使用采样率时间基或支持的编码器 time_base 生成连续段内 PTS。重采样延迟/尾部 flush、最后不足帧大小及编码 padding 需要校验容器可表达的有效样本长度；不支持时明确告警/失败而非伪造零延迟。

音轨本身晚于 S 开始时保留该偏移，不强制插入静音或归零；真实间断/重叠时间戳不通过无说明地拼接消除。首版建议对不连续且无法可靠保持的音轨拒绝精确导出，后续仅在明确策略下支持补静音或分段，属于 OP-05 支持范围。输出以视频显示区间为基准，音频精度受采样及编码/容器约束；同步阈值按测试锁定，不声称视频帧级精度意味着音频零误差。

### 10.5 多流 mux、终止及验证

可采用单 demux 读取所有选中音视频包，分别送各解码器，并在统一 mux 上下文中按 FFmpeg 交错写入规则提交编码/复制包。若不同流编码延迟导致缓存增长，限制包缓冲及可接受交错跨度；不能丢包来满足内存上限。各流输入 EOF 与达到边界的状态独立；视频需要后续参考，音频可能有剩余帧，只有所有选中流完成裁剪与 flush 后写 trailer。输入错误/取消不当正常 EOF 处理；导出任务仍为失败/取消。

独立验证器重新打开临时输出：
- 检查容器可读、主视频流及所选音轨数量、声明保留的属性、实际格式、有效时长；独立解码必要范围，首版建议完整解码验证以捕获损坏（成本单独计时）。
- 快速模式记录输出首末显示时间、实际音视频流边界及预计/实际偏差；能可靠与源对应时保存 FrameKey，不能对应则标 unknown 并显示不确定状态。可解码不等于已证明每个依赖关系，支持范围须由 OP-04 夹具验证。
- 精确模式比较输出显示帧数、排序、相对 PTS/帧持续时间与提交的源帧清单，容差由输出 time_base/支持测试锁定；合成帧编号夹具独立核对每帧身份。真实有损输出不声称通过像素哈希直接等同源帧；若需更强对应证明，用可靠帧标识夹具及过程记录，不伪造源映射。
- 音频核对源到目标轨映射、起点偏移、有效采样长度/时间轴、音视频同步标记和 OP-05 容差；不以文件总时长代替逐流验证。
- 失败或不支持的计划不得产生 Succeeded；存在允许的偏差或未能可靠对应的快速边界时按已确认支持策略记录警告，不误报精确。

### 10.6 输出事务及文件安全

`OutputTransaction` 在目标目录创建唯一临时文件，使用实际容器格式（不能让 .tmp 后缀自动误选格式）。预先检查规范化绝对路径、Windows 保留名、非法字符、Unicode/长路径、目标与源文件身份（含硬链接/重解析点等能力可验证时）以及输出重名。默认不覆盖；命名候选为 sourceStem_match_001.mp4，编号/扩展名由配置及所选容器确定，冲突显示并请求新名称或使用预先配置的安全后缀策略。批量计划共享路径预留，避免两个 worker 同时写同名。

顺序：创建 temp → 写头/数据/尾 → 关闭 IO → 独立验证 → 在同目录以不覆盖方式提交最终文件（Windows 原生无替换移动，具体原子行为和长路径能力需验证）→ 记录成功。最后提交前再检查源身份及路径冲突；若外部进程抢占目标，返回 Conflict，绝不覆盖。取消在提交前检查；进入不可中断提交区后，以实际是否已提交决定终态，不能既产生已提交输出又报告「无文件」；清理/留存临时文件的结果记录。磁盘不足、编码失败、验证失败不得覆盖原始录像或现有输出。

### 10.7 输出显示属性与同质量约束

ClipRequest/ExportPlan 记录源 coded/display size、SAR/方向/色彩属性、用户选择的编码器、quality/bitrate/preset 与约束、计划输出 coded/display size 和所有变更及确认。默认保持源显示栅格大小、方向与显示宽高比；已应用方向变换时等价重建元数据，避免二次旋转。快速复制保持码流内容（仅允许必要无损封装/BSF）；精确重新编码有损时不能声称源像素完全不变，需用 OP-05/08 锁定的质量指标、颜色处理和同步要求验收。对奇数尺寸、非标准 SAR、HDR/高 bit depth、动态尺寸等，先查询并实测支持的组合；不能原样保留则明确拒绝或列出经用户批准的替代编码器/转换，不静默取偶数、降低分辨率、裁切或改变颜色。分析/预览分辨率不得参与编码尺寸计算。

性能比较使用固定源帧区间、输出尺寸/显示属性和质量条件。软件和硬件编码器的 CRF/CQ/QP 或 preset 数值不可直接视为同等质量；应对解码后同一源帧按锁定色彩/对齐口径比较质量（例如 PSNR/SSIM，并辅以视觉/特定内容检查）、输出码率/大小及同步，候选需通过质量门槛后才比较速度和资源。若原质量不可由另一后端满足，不因 AUTO 自动启用。快速与精确模式边界/压缩语义不同，分别报告，不以快速模式冒充帧精确加速。

## 11. Win32 GUI、预览与交互详细设计

### 11.1 窗口组织

Win32 GUI 主线程持有全部 HWND、菜单、对话框和渲染对象。建议 MainWindow 组合 SourceListPane、VideoView、ProfilePane、TimelineView、MatchListPane、JobPane；使用 Common Controls 的列表及树、原生文件对话框（如 IFileOpenDialog），Direct2D/DirectWrite 候选负责画面与时间轴。窗口布局随 DPI/尺寸重新计算，键盘可访问；不用颜色单独表示异常。界面实现不直接读写数据库、FFmpeg 句柄或工作线程内存。

| 控件/区域 | 核心命令和展示 |
|---|---|
| 工程/文件菜单 | 新建、打开、保存、另存、导入多个本地文件、关闭；未保存修改提示 |
| SourceListPane | 源列表、媒体信息、profile 选择、导入失败、独立任务状态 |
| VideoView | play/pause、seek、prev/next、当前真实帧和 PTS、匹配框、显示变换、预览音轨选择 |
| ProfilePane | 新建/复制/删除/保存 profile，START/END 模板、截图、模板 ROI/搜索 ROI、阈值/尺度、试匹配 |
| TimelineView | 时间轴缩放/平移、播放指针、覆盖轨、原始命中/模式轨、事件轨、对局轨、实际/计划剪辑边界 |
| MatchListPane | 对局编号、起止时间/帧、原始状态、reviewStatus、问题、人工编辑、排除/确认导出 |
| JobPane | 单任务与批量进度、Queued/Running/Cancelling/终态、取消/重试、输出路径和结构化错误 |

### 11.2 消息与应用命令

UI 事件（WM_COMMAND、WM_NOTIFY、WM_PAINT、WM_SIZE、WM_DPICHANGED 等）转换为 app command。app 负责修改编辑模型、提交任务及发布不可变 ViewModel。worker 通过有界/coalesced notification queue 和自定义 WM_APP 消息唤醒 UI；消息仅传稳定 token 或安全持有的事件，不传悬空指针。UI 线程拉取最新快照并更新窗口，进度/预览帧可合并，错误和终态不可丢失。主窗口关闭时请求停止任务、取消预览并按可验证终态清理队列；不在 UI 消息处理函数内无限 join 或等待 worker 回调 UI。DPI 变更重新计算显示内容矩形，不改变原始 ROI。

应用状态包括当前 project revision、selectedSource、selectedAnalysis、selectedFrameKey、profile draft、selectedMatch、preview generation、export plan revision。每次快速拖动 seek 增加 generation，废弃旧请求的 UI 展示；保留最新一次 seek 的真实结果，不显示过时帧为新目标。任务结果按 sourceId 和 generation/revision 应用，切换视频不能把 A 的结果显示到 B。

### 11.3 有声预览

建议使用独立 PreviewSession 和有界解码队列。CPU 基线先完成暂停/seek/逐帧与静音视频定位，再验证有声播放（最终 FR-03）；Windows 音频后端建议 WASAPI 共享模式或其他经过验证的原生 API，尚未锁定。以音频播放时钟（若有音轨）或 QueryPerformanceCounter 等单调时钟映射到媒体时间轴；选定音轨的原始偏移与统一原点一致。渲染选择到期显示帧，迟到可为实时预览丢弃过期展示但不改变媒体索引、检测或导出帧；显示真实当前帧 PTS。暂停冻结时钟；seek 重置解码、音频缓冲和时钟，以目标真实帧重新开始；上一/下一帧在暂停模式逐帧定位。音频不可用时明确显示静音/不支持原因，不宣称有声同步已经实现。

### 11.4 时间轴、ROI 与人工复核交互

时间轴屏幕 x 位置对应当前 viewport [t0,t1)，按有理数媒体时刻或经过检查的 GUI 转换映射；绘制大量命中时按像素聚合显示（只为渲染，不改变证据），放大后逐帧显示。拖动 start/end 边界先预览候选时间，松开时经 BoundaryResolver 对齐至实际帧，提交单条 EditCommand；区间 invalid 时显示错误，不静默交换 start/end。可通过输入帧号或 PTS 定位（仅在可靠索引存在时）。

ROI 编辑冻结当前帧，分别选择「模板 ROI」与「搜索 ROI」模式，显示坐标、模板裁片和归一化搜索区域；保存时通过 profile 校验。试匹配使用独立轻量任务及当前 profile draft 快照。异常候选显示证据、缺失边界及重叠对象，用户可选择实际帧补全、重新配对、排除或确认。快速模式显示预计实际切割边界和偏差，用户可切换精确模式；遇未确认流排除则先显示具体清单。批量导出只选择合法且已授权的对局。

### 11.5 屏幕/DPI 自适应及资源控制界面

建议应用 manifest 与线程 DPI 上下文采用 Per-Monitor V2（目标 Windows 11 发行版/构建号及支持范围按 OP-06 验证）。使用显示器实际工作区而非全屏像素或固定 1080p；Win32 客户区尺寸和控件布局使用明确的逻辑单位/DPI 转换。处理 WM_DPICHANGED 的建议窗口矩形、WM_SIZE、显示器配置变化和最大化/还原；重建 DPI 相关渲染资源、字体、图标、视频内容矩形与 ROI 逆映射。正常工作区多面板并列；窄/低工作区折叠非核心侧栏或切换标签，滚动/键盘保证导入、播放、截图、ROI、区间修正、分析、取消、导出可达，不强制固定像素最小窗口超出工作区。具体 DIP 切换断点在 P5 实测锁定；高 DPI 的 720p 可能实际可用逻辑面积很小，未支持组合须如实报告。

DPI/预览变更只影响渲染映射，不重新采样原始截图或改 profile、FrameKey、搜索区域、输出设置。跨不同 DPI 显示器移动窗口时若正在拖动 ROI，建议取消当前手势并按保存的源坐标重绘，避免混用坐标系。专项 PT-07 验证鼠标/键盘可达性、跨屏及源像素对应；不是已经完成兼容性测试。

设置界面提供 BALANCED（默认）、LOW_RESOURCE、HIGH_PERFORMANCE、CUSTOM 及高级线程/并发/预算，独立显示解码/模板匹配/编码后端和实际能力、回退原因；空间分析配置位于 profile/分析页，质量和编码配置位于导出页，不能由资源模式开关隐式修改。任务页显示请求与有效配置、实时或采样资源指标、处理进度和不可测状态，避免过高刷新频率本身成为负担。

## 12. 任务调度、并发、资源预算及错误恢复

### 12.1 JobScheduler

`JobScheduler` 维护任务图：Probe/Index、Analyze、TestMatch、Export、Save/Load 等。每任务有唯一 jobId、参数快照、依赖、资源需求、stop_source、状态、进度及输出证据位置。分析依赖有效媒体/profile；导出依赖合法 ClipRequest 与计划；单视频重复分析创建新 analysisId，不覆盖旧任务。多个视频排队调度；一个任务失败不停止无依赖的其他任务，依赖失败则标不可运行并解释。

```mermaid
stateDiagram-v2
    [*] --> Queued
    Queued --> Running
    Queued --> Cancelled
    Running --> Cancelling: cancel requested
    Running --> Succeeded
    Running --> SucceededWithWarnings
    Running --> Failed
    Cancelling --> Cancelled: resources released
    Cancelling --> Failed: cleanup/operation failure
    Cancelling --> SucceededWithWarnings: commit already completed
```

每个任务恰好一个终态，通过串行状态转换或 compare-and-set 保证；图中的 Cancelling → SucceededWithWarnings 仅适用于取消请求与不可中断最终提交发生竞争、且提交已成功完成并满足原成功条件（导出已验证并无覆盖提交、保存已成功提交等）的情况。该边是概要设计 §10.2～10.3 任务终态契约的实现级细化，不增加新的终态，也不将部分结果升级为成功。以提交的线性化点及实际成功记录决定终态：取消在提交前生效且未提交则 Cancelled；提交失败则按实际失败返回 Failed；提交成功后取消来不及生效则 SucceededWithWarnings，记录已提交的文件/修订与取消未生效原因，返回对应成功结果。不能既发布成功输出又报告取消且无输出，不能用警告掩盖验证或提交失败。重复 cancel 幂等；重试新 jobId 与旧任务关联；不篡改历史结果。待人工裁决的计划不占用运行 worker。Windows 关闭/IO interrupt、OpenCV/编码器长调用的取消检查点均需测试。

### 12.2 有界流水线与资源控制

对一帧内存估算使用实际 stride×height（各平面求和）加对象开销；模板响应图约每个合法候选位置 sizeof(float)，另计积分图、模板缓存、编解码器内部缓冲、音频 FIFO、GPU 内存、结果排序及预览缓存。以配置的总资源上限分配同时分析/导出数、worker 数、FrameWork 队列容量、reorder credits 与磁盘证据分块大小。P1/P2 建立安全预算并测量，P7 按 OP-08 锁定性能目标；不预设适用任意硬件的固定线程数。

每队列同时受元素数和字节预算限制，push/pop 支持 stop，关闭后明确 EOF/Cancelled；持锁时不调用外部库或 UI 回调。所有对象释放后归还信用和资源令牌。避免 OpenCV 内部线程、FFmpeg decoder thread_count 与外层 worker 过度叠加，按锁定配置记录；可在性能评估时比较不同线程配置。资源不足返回 ResourceExhausted 或排队等待，不默默丢帧、关闭模板或降低精度。预览可独立使用小额度及优先级，UI 不等待后台分析。

### 12.3 进度、日志和故障

JobProgress 含 phase、processedDisplayFrames、decodedFrames、matchedFrames、matchedTemplateCalls、processedMediaTime、optional total、elapsed、warnings；总量未知使用不定进度。粗扫、精扫、时序、导出、验证分阶段显示；局部精扫窗口扩张会增加工作量，不虚构固定分母。Succeeded/验证提交完成前不显示最终成功。使用 steady_clock 测量耗时，各并行 worker 耗时总和与墙钟耗时分开统计。

每次失败提供 ErrorCode、消息、源/流/帧/路径/字段位置、底层库错误、任务终态、可否重试及部分结果位置。单帧异常和整个任务失败明确区分。对媒体断裂或读取错误首版采取保守终止/保留 Partial 策略，不跨不可恢复区间伪造检测。任务取消或重试时保留已完成的其他视频结果；清理失败也要记录。GPU 失败按 §6.3/12.4 的开关及回退许可处理，不把 GPU 失败误作检测 Miss。

### 12.4 运行模式、资源配置与 BALANCED 选择

运行设置（独立于 GameProfile，未发布 schema v1 草案）示例：

```json
{
  "schemaVersion": 1,
  "performance": {
    "mode": "BALANCED",
    "maxConcurrentAnalysisJobs": null,
    "maxConcurrentExportJobs": null,
    "maxMatchingThreads": null,
    "decoderThreads": null,
    "encoderThreads": null,
    "frameQueueCapacity": null,
    "memoryBudgetMiB": null,
    "gpuMemoryBudgetMiB": null,
    "hardwareDecoding": "AUTO",
    "hardwareMatching": "AUTO",
    "hardwareEncoding": "AUTO",
    "hardwareDevices": {
      "decoding": null,
      "matching": null,
      "encoding": null
    },
    "allowCpuFallback": true
  }
}
```

null 表示 auto（不是无限制或零），上述数字字段均可配置为正整数；解析后生成具体有限预算/并发/线程和队列上限（GPU 未用则不分配）。mode 枚举 BALANCED/LOW_RESOURCE/HIGH_PERFORMANCE/CUSTOM；自定义限额无论模式均不得突破。MiB 按 2^20 bytes 换算，检查溢出；GPU 共享内存与专用内存报告分开，预算针对可控分配，不能把共享内存全部当 VRAM。hardware* 独立枚举 OFF（CPU）、AUTO（可选择经验证后端）、ON（明确请求可用硬件后端）。allowCpuFallback 为 true 时 ON 不可用/运行失败可在等价质量条件下回退并告警；false 时 ON 不可用明确失败，AUTO 本身可选 CPU。不能保持精度/输出质量的回退不得静默执行；用户必须选择兼容策略。若导出中途切换编码器，应停止该临时文件，重新计划并从源重试完整导出，不混合不兼容码流。

**ON 的设备选择契约（NFR-16）**

可选 performance.hardwareDevices 为对象，decoding/matching/encoding 三个字段与各 hardware* 阶段一一对应；null/缺省表示未指定设备，非空值为能力枚举器提供的设备标识字符串。此对象与其字段均为可选，既有配置缺失时等价于三项 null；仍属未发布的运行设置 schema v1，不改变 GameProfile schema。字符串非空并通过能力解析，不接受负序号或仅凭 GPU 显示名称猜测设备。实际标识候选采用后端命名空间与可核验的设备标识（如 DXGI adapter LUID、CUDA UUID 或等价标识），由实现阶段根据后端实际 API 确定；不能证明跨 API 对应同一设备时保留后端各自身份，不伪造稳定映射。

| 对应 hardware* | 对应 hardwareDevices 字段 | 解析及执行 |
|---|---|---|
| OFF | null/缺省 | CPU；不启用该阶段的 GPU |
| AUTO | null/缺省 | 按能力、质量门禁、预算及已验证候选选择 CPU 或适用 GPU |
| ON | null/缺省 | 从满足该阶段能力、质量约束和预算的可用 GPU 中解析实际设备；若多个可行设备，按验证数据及已声明稳定规则选择，记录原因；没有可靠候选则报不可用 |
| ON | 非空设备标识 | 仅请求指定设备，不默默换另一 GPU；核验该设备对应的 backend、格式/codec/方法、资源、驱动与质量条件 |
| OFF 或 AUTO | 非空设备标识 | InvalidConfig，指出冲突字段；要求改为 ON 或清除指定设备 |

ON 选择结果不是保证 GPU 加速更快，也不绕过质量门禁。指定/自动解析的 GPU 不可用（设备不存在、标识失效、格式或方法不支持、质量验证不足、资源不足或运行失败等）时，依据 allowCpuFallback 及错误类别，只有在可满足原任务精度、边界、输出质量并可安全重试时才回退 CPU；记录请求设备、实际后端/设备、错误和回退原因。禁止回退时返回对应 Unsupported、ResourceExhausted 或实际运行错误，不默默切换设备或降质。AUTO 已允许初始选择 CPU；运行中回退同样记录，不违反质量/安全契约。单一 bool 的缺省建议 true（与示例一致），false 时不得将 ON 的 GPU 请求静默降为 CPU；AUTO 选择 CPU 仍合法。

设置界面仅列出实际枚举到的设备及各阶段能力，用户可分别选择 ON + 指定设备，或 ON + 自动解析设备。提交前冻结请求及有效配置，记录 requestedDeviceId、resolvedDeviceId、backendId、device/driver capability signature；设备或驱动改变须重新核验，不复用失效的选择缓存。不同阶段可选择不同 GPU；资源管理器按实际设备分别记账，CPU/GPU 之间或跨设备传输成本计入端到端测量。专项 PT-09 验证设备选择、无效/过期 ID、OFF/AUTO 与指定 ID 的互斥、回退允许/禁止及多设备条件（无实物时标未测），不增加独立验收编号。

ResourceManager 建议接口：resolve(settings, capabilities, workload, constraints) -> EffectiveResourcePlan；tryReserve(resourceKind, bytes/tokens, jobId) -> Reservation（RAII）或等待/ResourceExhausted；release 随资源生命周期归还；snapshot 返回实际受控计量、高水位及系统遥测。预算包含解码/转换持有的帧、响应图/积分图、模板缓存、音频 FIFO、队列/乱序缓冲、预览、编码及任务临时对象；外部库/驱动内部内存只能估计/监测并预留余量，不能保证 OS 实测总量严格不超过该配置。跨任务共享总预算；避免所有 worker 同时持有部分资源又等待其余资源，按统一顺序或一次申请完整工作集，预算压力时先释放/缩减安全并发，再等待或失败。CPU 线程数与占用率不同；线程上限不是 CPU 百分比保证。可选节流以采样指标调整并发/等待，不能改识别覆盖或编码质量。

BALANCED 决策流程：
1. 收集能力：Windows/CPU 逻辑处理器及可用内存，FFmpeg 构建/codec/像素格式、硬件设备/驱动，OpenCV 后端/方法及实际传输能力；探测只证明可尝试，不能证明性能或准确性。先应用每阶段 OFF/AUTO/ON 及设备选择约束，不把未经授权的 GPU 或 CPU 回退纳入可执行候选。
2. 生成候选：同一已选检测策略、空间/模板参数、输出质量约束下的 CPU/GPU 组合、并发/线程、工作区复用/等价分块。只有用户明确允许且已通过独立精度/质量验证的替代配置才作为独立候选；未验证的粗采样、降采样或编码质量更改不进入默认自动选择。
3. 剔除不满足媒体/设备/资源、准确性、帧边界、输出质量、音视频同步、GUI 响应约束的候选；缺少必要验证的后端不标可自动选择。
4. 从同环境同工作负载实测可行候选中剔除被支配方案（耗时和资源均不优且至少一项更差）；比较墙钟耗时、累计 CPU 时间、CPU 利用率、RAM 峰值、GPU 引擎/内存等。BALANCED 采用专项 §6 的归一化成本规则（权重/容差在 OP-08 测试前锁定，不能声称已有最优数字）；LOW_RESOURCE 优先资源，HIGH_PERFORMANCE 优先时间，CUSTOM 遵用户约束。
5. 缺测时采用保守的有界 CPU 基线（候选：单分析、单导出、低并发且统一资源仲裁），实际有限数值由 P1 按设备与最小工作集验证；未具备证据不声称最优。保存选择、环境签名、候选数据、有效预算和原因。设备/驱动/版本/codec/尺寸/profile/策略变化使不适用的比较缓存失效；运行中可只调整语义等价的调度，记实际变化。
6. 后端初始化或运行错误时按独立开关和回退策略处理；CPU 重算保持原 FrameKey、阈值及有效性检查；编码切换遵完整重试规则。没有合法候选时报告具体限制及可选操作，不能悄悄减帧、缩图、缩 ROI、降低输出质量或放松验收。

### 12.5 性能测量接口及采样

PerformanceCollector 建议输出 runId、阶段/任务、单调时间、源/策略/后端、工作量及定期 ResourceSample。CPU 使用进程累计 user+kernel 时间（候选 GetProcessTimes）求差；归一化 CPU 利用率为 ΔCPU_seconds/(Δwall_seconds×已声明的逻辑处理器基数)×100%，另记录未归一化核心等效百分比和累计 CPU 秒。不能以低 CPU 占用率推断低总 CPU 时间。RAM 同时记录 Working Set/PeakWorkingSet 与 Private Bytes/Commit（候选 GetProcessMemoryInfo 及采样），受控资源计量单独记录。

GPU 按设备、引擎（Compute/3D/Video Decode/Video Encode/Copy）和可获得的进程归属采样（候选 Windows 性能计数器/PDH、DXGI 显存预算/使用量或经验证的厂商接口）；专用/共享 GPU 内存分开。不能将异构引擎利用率直接求和为一个百分比，不将设备总量冒充进程量；DXGI 的进程相关预算/使用与实际专用/共享遥测分别标明口径。驱动/计数器不可用标 N/A 和原因，记录采样间隔/方法、短任务峰值漏采风险及测量开销。能耗若有可比设备遥测可选记录，不能由 CPU/GPU 百分比直接推导。GUI 与 benchmark 可使用相同采集接口；详细协议与结果 schema 见专项 §5/7。

## 13. 持久化、工程结构与交换格式

### 13.1 文件布局（用户工作目录，不是源代码仓库）

建议工程采用目录容器，用户可选择保存位置；不默认复制或移动源录像：

```text
MyProject/
  project.json
  profiles/<profileId>/<revision>/profile.json
  assets/templates/<sha256>.png
  analyses/<analysisId>/
    manifest.json
    frame-index/...
    detections/part-000001.jsonl
    coverage/part-000001.jsonl
    events.json
    matches.json
  edits/...
  exports/requests.json
  exports/results.json
  logs/...
```

源录像仅以路径与身份引用；模板图像为用户截图，按哈希存储，profile 中的相对路径必须经安全解析并位于允许的工程/配置资产范围内（防止绝对路径、.. 或重解析点逃逸）。可复用独立 profile 目录时复制小型模板资产或通过受管理的不可变资产引用；不得默认复制大型录像。JSONL 仅为长序列分块的候选存储格式，项目及 profile 主文件仍为 JSON。后续若要更换为数据库，不改变逻辑记录和验收。

project.json 建议含 schemaVersion、projectId、revision、sources[]、profileSnapshots[]、analyses[]（manifest 路径）、activeAnalysisBySource、editHistoryRefs、exportRefs、uiState。analysis manifest 保存 input identity、timelineRevision、profileRevision/hash、程序/依赖版本、策略、后端、开始结束时间、terminal status、覆盖、chunk 清单/记录数/hash、统计及诊断。完整与 Partial/Cancelled 的 manifest 分开标识。FrameKey、时间基、可选时间和边界均明确序列化；64 位整数 ticks/index 在 JSON 中按精确整数处理，跨 JavaScript 等可能失精度的交换接口使用十进制字符串并声明编码，不使用浮点近似。

### 13.2 保存事务、缓存与迁移

工程保存：取得不可变快照及 expectedRevision → 校验 schema/引用 → 先将新增资产、分块与修订写入同目录临时文件并验证 → 最后提交引用它们的新 project.json/manifest（单一可见入口）→ 记录 revision。旧入口和旧资产在提交前保持可用；崩溃可能产生未引用临时块，恢复时列出并安全清理，不误删仍被旧修订引用的文件。Windows 原子替换/备份语义按部署环境验证；保存失败不覆盖有效旧工程。路径和磁盘空间检查与 §10.6 一致。

加载：只读解析 → 检查版本 → 校验 ID、路径、哈希、引用和数据不变量 → 核对源文件身份 → 返回快照或结构化失败。源移动可由用户重定位并确认身份；文件发生改变则旧索引/分析/导出计划失效，原人工编辑保留待重新关联。分析缓存键至少包含源身份、流、timelineRevision、profile hash、算法/程序版本、预处理/后端语义、采样及边界策略；不复用不同源或配置的结果。

profile、project、analysis、exchange 各自 schemaVersion。当前 v1 仍是未实现设计；以后逐版本内存迁移 vN→vN+1，逐步校验，保留原件和 ID/时间/人工修订；未知/更高版本拒绝修改，允许显示版本和升级提示；合法扩展仅在 extensions 中原样保留。迁移失败或取消不覆盖，显式保存才提交新文件。记录迁移来源、目标、日期、诊断；检测语义变化使缓存失效。测试策略见概要设计 §13.1 和 AT-F04/F11/F26/N09。

### 13.3 CSV / JSON 交换及日志

交换格式至少声明 schemaVersion、source identity、streamIndex、timelineRevision、analysis/profile revision、单位/timeBase、0-based displayIndex、半开语义、start/end 边界及其质量、状态和编辑来源。CSV 候选为 UTF-8 RFC 4180 风格，列名稳定，空值表示 unknown，带 manifest/元数据或等价显式字段；JSON 为完整嵌套结构。检测输出含 templateId、score/method/direction、phase、bbox、coverage、异常，不能用空行表示正常 Miss。导入只生成待校验候选/新编辑记录，核对源、范围、版本、时间基及身份；无可靠映射的外部时间不得直接精确导出。

结构化日志按任务分文件，字段包括 UTC 或带时区的时间、level、jobId、phase、error code、sourceId、stream/frame（可选）、message、耗时/统计。日志轮转与总磁盘预算待 OP-08；避免不必要的用户数据，离线运行，不上传录像或截图。调试图像导出仅由用户显式操作。

## 14. 测试详细设计与可观测性

沿用需求 §12 的 AT ID，本文定义测试实现落点，不创建第二份需求/验收状态台账。以下测试均未创建或执行。CMake/CTest 组织 unit/integration 测试；GUI 手工自测以明确操作和截图/日志为证据；真实录像缺失时 AT-R01 保持 BLOCKED。

### 14.1 夹具与单元测试

| 夹具组 | 实现方式及主要断言 | 对应 AT |
|---|---|---|
| T-VIS | 程序生成非恒定模板、已知坐标嵌入及负帧；用独立 double 参考计算/容差校验三个方法及正负方向、阈值等号、ROI、尺度、常量/零能量及部分退化响应；核对 Hit/Miss/InvalidCandidate | AT-F05/F06/F17/F18/F19 |
| T-MEDIA | C++ FFmpeg 测试辅助器生成已知帧编号、PTS、时长的 CFR/VFR、非零 PTS、B 帧、可验证随机访问 GOP、异常时间戳、格式/显示变化；用独立真值表检查 seek、flush、帧序号及边界 | AT-F01/F02/F03/F10/F23/F24 |
| T-EVENT | 直接构造 FrameDetection/Coverage、长短模式、阴性间隙、Unknown、重复模板、冲突、EOF；断言精确事件数、anchor、pair IDs、reviewStatus、重叠 | AT-F07/F08/F09/F20/F21/F22 |
| T-APP | 多 profile、源身份变化、schema 错误、哈希错误、revision 冲突、undo/redo、批量任务取消/乱序；注入 IO/权限/磁盘不足/输出重名 | AT-F04/F11/F12/F13/F25/F26/F27、AT-N05/N06/N07/N09 |
| T-ENV | 干净 Windows 11 客户端 CPU-only、可选 GPU、短/长录像、资源上限、无开发工具运行、依赖清单及离线验证 | AT-F16、AT-N01/N02/N03/N04/N08/N10 |
| T-METRICS | TP=8/FP=2/FN=2、零分母、事件多对一、边界误差、区间 IoU、计时及覆盖真值 | AT-F14 |
| T-REAL | 合法真实录像与人工标注，独立调参/测试，DENSE 与 COARSE_TO_FINE 比较；样本待提供 | AT-R01 |

关键测试补充：

1. **时间轴**：构造不等间隔 PTS、重复 PTS、未知尾帧时长、不同流时间基与非零原点；验证有理数比较、ceil 映射、EndOfMedia、从头/局部 seek 结果一致或显式不确定。不得把 packet DTS、avg_frame_rate 当显示 PTS。
2. **匹配**：全部有效但低分必须返回 Miss，部分非法响应不可屏蔽合法最佳位置，全部退化 InvalidCandidate；非法 ROI 独立错误。正反阈值等号；同分 tie-break 和多尺度映射稳定；GPU 与 CPU 临界值按锁定策略比较。
3. **时序**：minHits 按不同显示帧计；maxGapMs 在小于、等于、大于边界分别测试，Unknown 不作 Miss；同类不同模板合并保留证据，START/END 重叠不按分数裁决；[25,175) 恰为 150 帧，前后扩展重叠明确提示。
4. **粗精扫描**：短模式完全落于采样间隔内、仅一个粗命中、两个精窗口重叠、窗口边缘仍 Hit、seek 无法定位、取消等；独立统计解码次数和匹配次数，未覆盖不是阴性。
5. **导出**：对包含两局的录像分别执行快速和精确模式，每种模式均产生两个独立、可解码且与各自 ClipRequest 对应的视频文件（AT-F10），不得合并对局；使用合成帧编号及两条含可识别同步标记的音轨、不同音轨起点、字幕/附件；精确选择 [10,20) 独立解码恰为源帧 10 至 19，验证时间关系和音频样本边界；快速请求非随机访问起点，检查预计/实际差、可解码性及不支持开放 GOP 的处理。测试容器不支持某选中音轨、排除确认、时间基量化失败、取消、磁盘不足、目标抢占；原文件与现有输出哈希不变。
6. **GUI 与任务**：高 DPI 留边截图逐像素对齐、播放/暂停/逐帧与有声预览时钟、拖动快速连续 seek 不显示过时帧、批量独立状态、取消后无死锁、undo/redo、重启恢复；长视频验证帧缓冲不随时长线性增长。
7. **持久化与安全**：JSON round-trip、未知版本、错误类型、路径逃逸、资源哈希不符、迁移或保存中断、Unicode/长路径、缓存 revision 不匹配、用户重定位；验证旧工程仍可用。
8. **依赖**：CPU-only 环境不安装 YOLO、Python 或 ffmpeg.exe，实际运行完整工作流；GPU 不支持时可回退，发布包按 AT-N10 核对许可材料。

### 14.2 真实录像评估实现

沿用概要设计 §14.1 与需求 §9。标签记录 eventType、source/stream、firstHit、lastHit、期望边界、未知/歧义、matchId；调参集与最终独立测试集按源录像/场次拆分，不允许同一局及衍生裁片跨集合。记录模板样本来源、profile revision、拆分清单、阈值、采样率、容差及版本，测试集运行前锁定。没有真实样本时不声称 99% 或 2 帧目标达标。

对每个源/类别，建立预测与标注的二分图，仅时间差在已锁定容差内的边可配对；求最大匹配数、在此条件下最小总绝对时间差（候选最小费用最大流或经过验证的等价算法），稳定 ID tie-break。报告 TP、FP、FN；Precision、Recall、F1 分母为零则 N/A；F1 可直接按 2TP/(2TP+FP+FN) 计算。配对正确必须两个事件匹配到同一真实完整对局且组成同一预测对局，分母为真实完整局数。另报错误配对、不完整候选、半开时间区间 IoU、匹配事件的绝对帧/时间误差、均值/中位数/P95/最大/超过 2 帧比例，漏检独立统计。P95 计算口径在测试前声明（例如 nearest-rank），不以漏检样本剔除来美化指标。对精检测和粗采样比较事件召回、边界精度、覆盖与 wall-clock；预声明接受标准和容差（OP-08），样本不足标限制。

### 14.3 测试结果与性能记录

每次执行记录 AT ID、子项、日期、代码提交、环境/依赖、夹具版本/哈希、配置、期望、实际、PASS/FAIL/BLOCKED/NOT_RUN 及证据路径，主状态维护在需求追踪表或其约定的结果入口。不得以文档检查替代软件验收。计时用 steady_clock，对 probe/decode、预处理、matchTemplate/有效性检查、粗/精扫描、temporal、编码、mux、验证、总耗时分别记录；并发阶段累计耗时与墙钟分开。记录峰值 RAM/显存、队列最高水位、CPU/GPU 后端、实际解码/匹配次数。AT-N04 的 GUI 响应预算、AT-F06 数值容差和 AT-F24 音视频时间容差应在相应用例执行前锁定，不事后修改标准。

### 14.4 分辨率兼容与专项基准实现

新增候选 acgv_bench，复用同一媒体、视觉、分析、时序及导出模块，不另写不同识别实现。命令行测试驱动读取固定 fixture manifest、profile、run configuration 与质量约束，可分别运行探测/解码、预处理/匹配、完整扫描、导出与端到端；参数、版本、环境和结果以 JSON/CSV/日志输出。GUI/DPI 及资源压力另用集成/人工用例，确保真实窗口、ROI 和跨屏切换。专项 [PERFORMANCE_TEST_PLAN.md](PERFORMANCE_TEST_PLAN.md) 定义 PT-01～PT-11、输入矩阵 R01～R18（首轮 R01～R14）、场景 G/S、基线、质量门槛、重复测量及结果格式。R/G/S 为夹具/场景，PT 为测试组，AT 为验收用例；其多对多覆盖与新增 AT 的反向索引见专项 §4.2～4.3；需求 §12 仍为唯一验收台账。新增 AT-N11～N17 的实现验证按专项执行，未实现/测试，不声明具体分辨率、GPU 或占用数字已经达标。

## 15. 实现顺序与详细设计覆盖

本章保持既有阶段与验收映射。AI Agent 实际开发采用 docs 目录的 [ROADMAP.md](ROADMAP.md) 的稳定任务 ID、前置依赖、完成条件及 [PROGRESS.md](PROGRESS.md) 的单一实施任务状态台账；不新增独立 AT/OP。Windows 11 平台验证贯穿 P1、P5、P8，具体见路线图。

开发阶段沿用概要设计 §15，不另设路线或改变优先级。下表给出实现单元与本文细节落点；验收状态仍以需求 §12 为准。详细设计级需求导航见 §15.1。

| 阶段 | 预期交付/依赖顺序 | 本文设计章节 |
|---|---|---|
| P0 | 文档修订、ROADMAP/PROGRESS、登记 DF-01-2026-12-08 冻结和独立实现授权 | §1,16 |
| P1 | Windows 11 实际环境/构建与启动 smoke、CMake/依赖锁定候选 → core → FFmpeg RAII/probe → decode/索引/seek → T-MEDIA 子项；记录 OP-06/07；PT-01/03 | §2～4,14 |
| P2 | profile/schema/资产 → CPU 模板匹配与有效性检查 → ROI/试匹配核心接口 → T-VIS；有真实样本再作 OP-01/02 结论；PT-02/04 | §5～6,14 |
| P3 | 有界检测流水线 → DENSE → 粗细策略 → 事件/配对/边界 → T-EVENT；OP-02/03 真实参数保留；PT-05 | §7～8,12,14 |
| P4 | ExportPlan/流策略 → 安全 remux → 精确视频/音频 → 输出事务/验证；OP-04/05 支持范围锁定；PT-06 | §10,14 |
| P5 | app/Win32 窗口 → 预览/ROI → 时间轴/人工修订 → Windows 11 实际 GUI 单视频端到端；PT-07 | §9,11～12 |
| P6 | 批量、持久化、任务恢复、错误注入；逐项验证 P0 需求；PT-08 | §9,12～14 |
| P7 | 交换格式、真实样本评估、性能、可选 GPU；关闭相应 OP 或记录未达标；PT-09/10 | §6.3,12～14 |
| P8 | 干净 Windows 11 Release 部署、端到端回归、许可证及分发门禁；PT-11 | §2,14,16 |

接口可先以合成夹具验证，不因 OP-01 缺失停止 P1/P2 合成工作；不同阶段需有真实输入或平台能力时只阻塞对应验收，不能宣称阶段所有门禁已过。本文定义实现依据和阶段门，实际代码与验证进度见 PROGRESS。

### 15.1 需求到详细设计章节导航

以下仅为从上游需求追踪矩阵到实现细节的轻量导航索引；D§ 为概要设计章节（直接取自需求 §12.1），DD§ 为本文章节。AT ID 仅供定位原验收用例，不在此重述验收条件、优先级或状态，不建立独立的需求/测试台账。需求 §12 始终为唯一权威矩阵；后续上游变化时同步校对本索引。表中范围表示包含相应首尾章节及其子节；测试实现统一见本文 §14。

| 需求 | 上游概要设计 D§ | 详细设计 DD§（主要实现落点） | 上游自测 |
|---|---|---|---|
| FR-01 | D§4,11 | DD§4.1–4.4, DD§11.1–11.3 | AT-F01 |
| FR-02 | D§4,11 | DD§3.2, DD§4.1–4.4, DD§11.1, DD§11.3 | AT-F02 |
| FR-03 | D§4,11 | DD§4.3–4.5, DD§11.1–11.3 | AT-F03 |
| FR-04 | D§5,13 | DD§5.1, DD§5.2, DD§11.1, DD§13.1–13.2 | AT-F04 |
| FR-05 | D§5,11 | DD§4.5, DD§5.2, DD§11.4 | AT-F05 |
| FR-06 | D§6 | DD§5.1, DD§6.1–6.3, DD§3.3, DD§3.5 | AT-F06 |
| FR-07 | D§8 | DD§8.1–8.4 | AT-F07 |
| FR-08 | D§8,11 | DD§7.1, DD§8.1–8.4, DD§11.1, DD§11.4 | AT-F08 |
| FR-09 | D§8,10,11,13 | DD§8.5, DD§9.1–9.2, DD§11.4, DD§13.2 | AT-F09 |
| FR-10 | D§9,11 | DD§9.2, DD§10.1–10.6, DD§11.1, DD§11.4 | AT-F10 |
| FR-11 | D§10,13 | DD§3.2, DD§3.5, DD§13.1–13.2 | AT-F11 |
| FR-12 | D§11,12 | DD§11.1–11.2, DD§12.1–12.3 | AT-F12 |
| FR-13 | D§5,13 | DD§5.1–5.2, DD§13.1–13.2 | AT-F13 |
| FR-14 | D§14 | DD§13.3, DD§14.1–14.3 | AT-F14 |
| FR-15 | — | 撤销，不实施 | — |
| FR-16 | D§12,14 | DD§6.3, DD§4.5, DD§10.1, DD§12.2, DD§14.1, DD§14.3 | AT-F16 |
| FR-17 | D§5,6 | DD§5.1, DD§6.1–6.3, DD§8.1–8.2 | AT-F17 |
| FR-18 | D§5,6,11 | DD§5.1–5.2, DD§6.2–6.3, DD§11.4 | AT-F18 |
| FR-19 | D§5,6 | DD§4.5, DD§5.2, DD§6.1–6.2 | AT-F19 |
| FR-20 | D§7 | DD§7.1–7.3, DD§8.1–8.2 | AT-F20 |
| FR-21 | D§8 | DD§8.3, DD§8.5, DD§9.1, DD§11.4 | AT-F21 |
| FR-22 | D§8,11 | DD§8.2–8.5, DD§9.2, DD§11.4 | AT-F22 |
| FR-23 | D§9.1,9.3 | DD§10.1–10.2, DD§10.5–10.6, DD§11.4 | AT-F23 |
| FR-24 | D§9.2,9.3 | DD§4.2–4.4, DD§10.1, DD§10.3–10.6 | AT-F24 |
| FR-25 | D§9.3,12 | DD§10.6, DD§12.1–12.3, DD§11.1–11.2 | AT-F25 |
| FR-26 | D§10,13 | DD§3.2, DD§3.5, DD§13.3 | AT-F26 |
| FR-27 | D§9.3,13 | DD§4.1, DD§10.6, DD§13.1–13.2 | AT-F27 |
| NFR-01 | D§1,11,15,17 | DD§1, DD§2.1, DD§11.1–11.3, DD§14.1, DD§16.2 | AT-N01 |
| NFR-02 | D§1,4,6,9,17 | DD§1, DD§2.1, DD§4, DD§6, DD§10, DD§14.1, DD§16.2 | AT-N02 |
| NFR-03 | D§12 | DD§1, DD§4.5, DD§6.3, DD§12.2, DD§14.1 | AT-N03 |
| NFR-04 | D§12,14 | DD§7.1, DD§11.2–11.3, DD§12.2, DD§13.1, DD§14.3 | AT-N04 |
| NFR-05 | D§10,12 | DD§3.3–3.5, DD§7.1, DD§12.1–12.3 | AT-N05 |
| NFR-06 | D§9,13 | DD§4.1, DD§10.6, DD§13.1, DD§13.3 | AT-N06 |
| NFR-07 | D§9,11,13,17 | DD§4.1, DD§10.6, DD§11.1, DD§13.2, DD§14.1, DD§16.2 | AT-N07 |
| NFR-08 | D§2,3,10,14 | DD§2.1–2.2, DD§3.3–3.5, DD§14.1 | AT-N08 |
| NFR-09 | D§5,13,14 | DD§3.2–3.5, DD§5.1, DD§6.2, DD§13.1–13.3, DD§14.2–14.3 | AT-N09 |
| NFR-10 | D§1,15,17 | DD§2.1, DD§14.1, DD§15, DD§16.2 | AT-N10 |
| NFR-11 | D§4,5.3,9,14.2 | DD§4.1, DD§4.5, DD§5.3, DD§10.7, DD§14.4 | AT-N11 |
| NFR-12 | D§11.1,14.2 | DD§5.2, DD§11.5, DD§14.4 | AT-N12 |
| NFR-13 | D§4,5.3,9,14.2 | DD§3.5, DD§4.5, DD§5.3, DD§6.4, DD§10.7, DD§14.4 | AT-N13 |
| NFR-14 | D§12.1,14.2 | DD§7.1, DD§6.4, DD§12.2, DD§12.4, DD§12.5, DD§14.4 | AT-N14 |
| NFR-15 | D§12.1,14.2 | DD§6.4, DD§10.7, DD§12.4, DD§12.5, DD§14.4 | AT-N15 |
| NFR-16 | D§12.1,14.2 | DD§4.5, DD§6.3, DD§10.7, DD§12.4, DD§12.5, DD§14.4 | AT-N16 |
| NFR-17 | D§12.1,14.2 | DD§2.1, DD§12.5, DD§14.3, DD§14.4 | AT-N17 |

AT-R01 为真实录像验收，关联需求及阻塞状态见需求 §12.1；概要设计 §14.1 对应本文 §14.2～14.3，并涉及 §5～8 的配置、匹配、检测及时序实现。该验收仍需 OP-01/02/03/08，不能以合成夹具或文档索引通过代替。

## 16. 开放问题、风险与需人类决策事项

继续以需求 §11 OP-01～OP-08 为唯一台账。本文仅列对应实现验证和决策时点，不改变 OPEN 状态或新增业务需求。

| OP | 详细设计中的影响 | 何时处理 |
|---|---|---|
| OP-01 | 游戏 profile、模板实际可识别性、真实数据 | P2 真实验证前由用户提供合法可用录像/截图；合成验证可先做 |
| OP-02 | 尺度/宽高比、锚定 ROI、有效区域、方差警告、模板阈值、空间与时间采样/窗口 | P2/P3 用调参集校准、独立测试；不能达到目标时先报告，不擅自换算法或启用降采样 |
| OP-03 | FIRST_HIT/LAST_HIT、Unknown/冲突、时长/偏移、结算保留 | P3/P5 游戏专用默认值前；保守策略为本文建议 |
| OP-04 | 原点、可靠时间戳、seek、快速随机访问及对齐偏差 | P1 做基础验证，P4 锁定支持范围及偏差 |
| OP-05 | 容器/编码器、奇数尺寸/显示属性、输出质量、音轨/字幕/附件策略、有声同步容差 | P4 前完成同质量候选验证；需要变更需求、降质或排除内容时由用户明确裁决 |
| OP-06 | 工具链、Windows 11 发行版/构建号/架构与真实运行证据、长路径、GUI/DPI、编解码及 GPU/遥测能力 | P1 实际 Windows 11 环境与 CPU/媒体基线，P5 屏幕与 GUI 支持，P7 GPU 与遥测能力，P8 干净客户端包验收 |
| OP-07 | 实际依赖版本、项目许可证、链接与分发 | P1 记录构建清单，P8 发布前由用户决定项目许可证并完成审查 |
| OP-08 | 数值容差、数据集、性能/内存预算、质量门槛、平衡权重及验收口径 | 各自测执行前锁定相应容差；P7 正式真实/性能评估前完成专项比较 |

### 16.1 DF-01 冻结记录与变更边界

- **DF-01（文档基线冻结，FROZEN）**：用户于 2026-12-08（Asia/Singapore）明确指令“冻结需求分析、概要设计、详细设计和性能测试计划文档”，并在同条指令中要求“开始代码实现”。两项授权分别成立，不再等待重复确认。
- **基线标识：DF-01-2026-12-08**。冻结前候选源提交为 `e3778477e12701595101ac14fc5eef7185717848`；本次只修订文档状态、版本、入口路径和授权记录，既有 DEC/FR/NFR、开放项、算法/输出质量约束及验收条件保持不变。

| 冻结文档 | 冻结版本 | 冻结前候选版本 |
|---|---|---|
| [需求分析](REQUIREMENTS.md) | v0.5 | v0.4 |
| [概要设计](DESIGN.md) | v0.5 | v0.4 |
| [详细设计](DETAILED_DESIGN.md) | v0.4 | v0.3 |
| [性能测试计划](PERFORMANCE_TEST_PLAN.md) | v0.3 | v0.2 |

**提交定位：** 上表四份冻结文件属于首次登记本基线标识及 FROZEN 状态的同一 Git 提交；通过 `git log --reverse -G 'DF-01（文档基线冻结，FROZEN）' -- docs/DETAILED_DESIGN.md` 可定位。后续执行证据引用该真实提交 SHA，不在本提交文件中虚构自指 SHA。ROADMAP/PROGRESS 是持续维护的实施管理文档，迁移至 docs 后继续更新，不列入这四份规范文档的冻结范围。

**冻结边界：** DF-01 只确定文档基线，不关闭 OP-01～OP-08，不更改需求 §12 的 AT 状态，不把建议技术选型、待校准参数、Windows 11 支持范围或性能数据视为已验证。后续实测记录与台账可更新；如需修订规范性内容，递增版本、保留本基线和差异说明。涉及已确认业务需求、算法、平台或质量门槛的变化仍需用户明确决策；现有约束内的常规实现细节按路线图自主推进。

- 本次详细设计落实已确认的 DEC-13/14，未产生必须立即改变原 DEC-01～DEC-12 的问题。建议的内部接口名、资产分块形式、保守 Unknown 处理、快速模式对齐候选、WASAPI/Direct2D、CMake 目标和测试组织均为可修订实现细节或既有 OP 的候选方案，不代表用户已选定。

未来若实际模板匹配无法满足业务目标、快速模式无法安全复制特定媒体、精确导出无法保留要求的时间轴、必须改变已确认需求/技术路线或出现分发许可选择，应立即向用户给出问题、证据、备选及推荐；未经确认不得擅自改用 YOLO、外部 FFmpeg CLI 或缩减已确认范围。可推迟的事项按 OP 台账处理，不要求用户在当前文档阶段提前给出所有参数。

### 16.2 部署及参考资料

遵循概要设计 §17：记录实际依赖、构建选项、链接/分发方式、软件许可证和所需声明/材料；在干净 Windows 11 客户端 CPU-only（不使用 GPU 计算/媒体加速）环境用 Release 部署包验证 AT-N01 等；记录真实 OS/构建号、架构、包身份与核心工作流证据；Windows Server CI 或其他 OS 不能替代 Windows 11 验收。未关闭 OP-07 不正式分发。本文不作法律许可结论或声明未测试的平台受支持。

实现时按锁定版本核对官方 API 和示例：[OpenCV 模板匹配接口](https://docs.opencv.org/4.x/df/dfb/group__imgproc__object.html)、[FFmpeg 库 API](https://ffmpeg.org/doxygen/trunk/index.html)、[FFmpeg 示例](https://ffmpeg.org/doxygen/trunk/examples.html)、[Win32 桌面应用文档](https://learn.microsoft.com/en-us/windows/win32/)。参考开源项目及复制限制沿用概要设计 §16。本文的 API 名称、流程与数值行为需通过实际构建和夹具验证，不把候选伪代码视作已编译代码。

本版登记四份文档冻结及代码实现授权；实际源码、构建、软件自测和性能验证以 PROGRESS 中的可复查证据为准。

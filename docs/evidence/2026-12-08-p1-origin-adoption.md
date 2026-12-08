# P1 原生时间资格与首呈现参考采用（2026-12-08）

## 1. 版本与结论

本检查点基于已推送并回读核对的 [f81839b](https://github.com/ncut-d1z/auto-cut-game-video/commit/f81839be556c1f513fba37f0702f2357ab600cfd)，继续 P1-T05-S04。实现版本为包含本文与源码的同一提交。[机器记录](2026-12-08-p1-origin-adoption.json)保存 65 份源码/构建输入的 SHA-256、实际命令及退出码、日志映射、冻结规范哈希和明确未验证的范围。

本轮实现真实采集后的只读证据句柄、原生 Matroska 时间资格检查，以及严格新 revision 上的首呈现参考采用。`ObservedFirstPresentation` 只表示所选参考来自当前支持范围内的各流首个解码呈现/有效样本观察；它不证明全局最小时间、完整时间线、可信尾端或导出资格。四份冻结规范与 `6996d35` 逐字节一致。S04 和父 P1-T05 保持 IN_PROGRESS。

## 2. 从诊断报告到可采用的采集句柄

既有 `collectStartEvidence` 继续返回可展示的 FFmpeg 解码观察 DTO；其首样本运算和历史 17 样本回归没有被追溯改写。DTO 不是无损容器语义证明，公开报告本身不能用于本轮新增的采用入口。

`collectStartEvidenceSnapshot` 调用实际 collector，随后在同一物理源快照和完整普通音视频流集合上核对原生 Matroska 时间资格，生成私有构造的 `CollectedStartEvidence`。调用方不能默认构造它，也不能从公开 DTO 构造它；复制和移动保留共享的只读记录，移动后的原句柄仍有效，修改展示副本不改变捕获记录。这是进程内类型及来源约束，不是密码学认证。

原生资格不完整时，相应 Observed/EmptyAtEof 被降为 Unknown；非 Matroska 容器为 Unsupported。已经 Unknown、Unsupported 或预算耗尽的逐流结果不会升级。只要普通流仍有未解决项，就清除共同候选。最终采用还会重算原始 Timestamp 与整数 sample offset，不只相信报告摘要或 commonCandidate。

## 3. 为什么检查原始纳秒值

独立作者夹具直接写入有限 EBML，保留原始 CodecDelay/DiscardPadding、Block 位置及 PCM 样本。测试同时检查原始结构、直接 FFmpeg C API 观察和生产采集入口，避免只用已量化的 FFmpeg 字段反推事实。

| 实际输入 | 宿主 FFmpeg 观察 | 新句柄资格 |
|---|---|---|
| 48 kHz、1 ms ticks，CodecDelay 为 1 或 10000 ns | initial padding 为 0，PTS 延迟也舍入为 0 | 原生非零延迟未被确认，Unknown |
| DiscardPadding 为 ±1 ns | 暴露的 skip 为 0 | 原生非零值不能精确表示为样本，Unknown |
| 48 kHz、DiscardPadding 为 ±354167 ns | 暴露为 17 样本；原始纳秒值与 17/48000 s 并不完全相等 | 旧 DTO 保留观察，新句柄 Unknown |
| 48 kHz、DiscardPadding 为 ±375000 ns 或 0 | 18 样本或 0，精确整样本 | 在其他资格均满足时可采用；尾端 skip 不加到起点 |
| DiscardPadding 为 ±268435456000000 ns | 相当于 3 × 2^32 样本，暴露的 uint32 skip 截断为 0 | Unknown；该输入是明确的非法语义压力负例，不是合法 priming |

原生检查接受精确整样本且样本数可由 uint32 表达的 PCM padding，拒绝上述舍入和截断。已有 collector 对带 padding 的 lacing、跨帧 skip、未知 packet/frame 对应关系的限制继续生效。一般音频 priming、AAC、Opus、MOV edit-list 等没有因此获得支持。

原生扫描按实际 TrackNumber 匹配音视频类型；普通 A/V 数量还需与 FFmpeg inventory 一致。当前检查范围包括有限单 Segment、支持的 TimestampScale、TrackTimestampScale=1、非零 CodecDelay/TrackOffset/SeekPreRoll、PCM S16 的采样参数、影响时间语义的结构和 Block 标志。存在未知长度、冲突的重复 Info/Tracks、相关内容编码/轨道操作、章节或链接语义、无法证明的结构时保守保留未知。一个音频轨道的未确认语义可以阻止该源所有音频的资格，而不冒认逐流映射已完整证明。

ClusterTimestamp 大于 2^53 时拒绝依赖 FFmpeg 的 double 转换；绝对 Block 时间为负时也不采用该观察。后者与相对已采用参考得到的负值不同，后文保留 −100 ms 相对时间的正例。

扫描使用借用的原生 FILE，前后检查源快照，恢复调用前逻辑文件位置；取消和错误同样恢复，恢复失败返回 IoError。它独立限制最多 1,048,576 个元素头、64 MiB 实际读取字节和 4096 个 TrackEntry，不缓存完整 Block 索引或像素。预算耗尽返回不完整、无资格的报告。该预算不计入原 collector 的解码预算，也不表示已约束 FFmpeg 打开/探测或整个进程 RSS。

## 4. 原点、revision 和索引一致性

`TimelineOrigin::revisedFromDecodedStarts` 要求当前原点具有完整的原生源绑定，核对源 ID、当前 revision、规范化路径、原生身份、大小、mtime、容器及完整普通 A/V inventory；即使参考数值不变，目标 revision 也必须严格增大。采用前后核对当前原生快照，逐流重算首呈现值，选择最早的首观察；相同值以流序号确定选择。所有流均 EmptyAtEof 时没有候选，拒绝采用。

成功结果为 `OriginState::ObservedFirstPresentation` / `OriginBasis::DecodedFirstPresentations`。旧原点保持不变；合成或遗漏 inventory 的 metadata 不会获得采用资格。同一 SourceId 指向另一物理文件、源文件在采集后变化、错误 revision 或未解决流均有负向回归。

`IndexedVideoReader::reopenWithDecodedOrigin` 创建独立原生 reader 和全新空索引，复核新会话快照、流集合及所选视频。新 metadata、origin、索引和 FrameKey 都携带新 revision，旧 FrameKey 被新 reader 拒绝。旧 reader 的索引、读取位置及对象成功/失败均不变；调用方需要显式安装新 reader，保留的历史对象仍能作为旧会话使用，没有声称全局撤销所有旧对象。再次采用必须重新采集当前 revision 的证据。

测试还覆盖预取消、采集预算耗尽、新索引零预算、未支持的 MP4 原生语义、全部跳过音频的真实 EOF、多个普通 A/V 流及不同主视频选择。采用失败不会吞掉旧 reader 的下一帧；新索引读满后仍不补造最后一帧结束时间。

## 5. 首观察不是全局最小值

真实 FFV1/Matroska 夹具给出原始 PTS：1000、1040、900、1120、1160、1200 ms。首呈现参考可为 1000 ms；后续 900 ms 帧的相对值必须保持 −100 ms。独立检查确认编码 payload 和全部画面未变。生产索引保留逆序标记，拒绝不可靠的时间映射；完整 EOF 不把该状态升级为全局已验证，也不制造末帧排除末时间。

另一实际输入给出绝对 PTS −40、0、40、80 ms。旧 DTO 如实保留 FFmpeg 的 −40 ms 观察，新原生资格保持 Unknown，从而不把容器绝对负时间解释为已确认的可呈现起点。

## 6. 独立夹具证据

[独立验证清单](logs/p1-origin-timing-fixture-verification.json)保存实际输入矩阵、7 条原执行命令及退出码、4 份夹具源码哈希和归档副本哈希；该工作不调用生产 parser/collector。

- Debug 和 Release 各验证 108 个 PCM 组合及 2 个六帧视频对照，各 84,702 项检查通过。PCM 组合是 2 个采样率 × 2 个 TimestampScale × 3 个 CodecDelay × 9 个 DiscardPadding；每种均比较手动 skip 和自动解码。
- 超大 padding 的独立 Release 压力验证为 2 个输入、2 种解码模式、39 项检查通过。
- 独立 Python 检查 218 个原始文件、69,003 项结构和样本检查通过。50 kHz 配合 1 ms ticks 的 Block 起点由作者量化，不能作为连续样本时钟证明。
- 9 份 JSONL、stderr 和检查器源码副本与原件逐字节及 SHA-256 一致。FFmpeg 时长估计诊断完整保留，未作为可信尾端事实。

详见 [Debug](logs/p1-origin-timing-fixture-debug.jsonl)、[Release](logs/p1-origin-timing-fixture-release.jsonl)、[压力记录](logs/p1-origin-timing-fixture-stress-release.jsonl)、[C++ 检查器](logs/p1-origin-timing-independent-inspector.cpp.txt)、[压力检查器](logs/p1-origin-timing-independent-stress.cpp.txt)和 [Python 检查器](logs/p1-origin-timing-independent-verifier.py.txt)。这些计数仅证明夹具和直接观察；生产行为结论来自下一节 CTest。

## 7. 正式构建与回归

环境沿用 Debian 13 x86_64、GCC 14.2、CMake 4.5.1、Ninja 1.13.2、FFmpeg 7.1.5 / OpenCV 4.10；[依赖证据](2026-12-08-p1-dependencies.md)记录版本与来源。严格警告和 Werror 保持启用。

| 配置 | 最终结果 | 原始日志副本 |
|---|---|---|
| Debug | CTest 16/16，0 失败/跳过 | [configure](logs/p1-origin-adoption-debug-configure.log)、[build](logs/p1-origin-adoption-debug-build.log)、[CTest](logs/p1-origin-adoption-debug-ctest.log) |
| Release | CTest 16/16，0 失败/跳过 | [configure](logs/p1-origin-adoption-release-configure.log)、[build](logs/p1-origin-adoption-release-build.log)、[CTest](logs/p1-origin-adoption-release-ctest.log) |
| ASan/UBSan | CTest 14/14：core 2 项、media 12 项 | [configure](logs/p1-origin-adoption-sanitizer-configure.log)、[build](logs/p1-origin-adoption-sanitizer-build.log)、[CTest](logs/p1-origin-adoption-sanitizer-ctest.log) |

九条最终 configure/build/ctest 命令均 exit 0，65 份源码及构建输入前后 SHA-256 完全相同，命令和快照见[命令记录](logs/p1-origin-adoption-commands.json)及[源码快照](logs/p1-origin-adoption-source-snapshot.json)。三配置均运行新增 `media.origin_adoption` 的 8 组/86 检查及 `media.timing_policy` 的 8 组/276 检查；旧 `media.start_evidence` 的 12 组/1156 检查、`media.locate` 的 9 组/491 检查及其他既有核心/媒体测试均回归。

初次构建遇到新增测试 FILE deleter 的 GCC 属性警告，使用普通 functor 修复；随后原点测试的 MP4/YUV420 夹具误用奇数尺寸，改为 64×48。保存[初次构建](logs/p1-origin-adoption-initial-build.log)及[重试 CTest](logs/p1-origin-adoption-retry-ctest.log)，机器记录保留对应 exit 1/8。这是测试代码和夹具配置修正，不是旧生产源码的失败对照。最终矩阵在修正后的同一 65 份输入上重跑，不降低编译或测试门槛。

Sanitizer 关闭 bootstrap/dependency smoke，`ASAN_OPTIONS=detect_leaks=0`，`UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1`。LeakSanitizer 未验证，第三方共享库未重新插桩。

## 8. 后续范围和依据

下一增量继续可信最终帧排除末边界和完整时间线审计，补充更广容器/编解码器的原生时间、priming、CodecDelay 和尾端证据。metadata 入口仍只产生 Provisional/Unknown；本轮新状态不能替代后续可信边界证明。没有使用平均 FPS、容器时长或 FFmpeg 猜测 duration 填补时间。

没有 Windows 11/MSVC/SDK、固定 Windows vcpkg 环境、长录像性能/内存或完整 AT/PT 产品验收结果。43 项父任务口径、P1～P8 的 0/40 状态不变；16 个 P1 工程子项为 10 DONE、5 BLOCKED、1 IN_PROGRESS。四份冻结规范和完整 AT/OP 验收状态未修改。

规则核对使用 [RFC 9559](https://www.rfc-editor.org/rfc/rfc9559.html) 和 [FFmpeg 7.1 Matroska demux 源码](https://ffmpeg.org/doxygen/7.1/matroskadec_8c_source.html)。后者展示原始纳秒 DiscardPadding 到样本的换算、uint32 skip 字段写入及 ClusterTimestamp 的浮点转换；项目通过结论仍以本检查点的实际输入和运行记录为依据。

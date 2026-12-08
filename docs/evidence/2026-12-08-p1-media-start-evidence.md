# P1 首呈现证据与真实异常 PTS 回归（2026-12-08）

## 1. 版本与范围

本检查点基于已推送并回读核对的 [dada001](https://github.com/ncut-d1z/auto-cut-game-video/commit/dada00188edb7ac80f9e2cc1b01f8c75d0e53a6e)，继续 P1-T05-S04。新增逐流首解码呈现/样本证据采集，并把真实缺失、逆序 PTS 文件接入生产索引和定位回归。实现版本为包含本文与源码的同一提交；[机器记录](2026-12-08-p1-media-start-evidence.json)保存 59 份源码/构建输入、九条实际命令、补充实验及日志哈希。

四份冻结规范与 `6996d35` 逐字节一致。S04 保持 IN_PROGRESS：本轮没有把共同原点从 Provisional/Unknown 提升为已验证，也没有推定最后一帧的可靠结束时间。

## 2. 所有普通音视频流的首呈现证据

`collectStartEvidence` 对每个普通音视频流分别从头打开受原生源文件快照保护的只读会话，一次只持有一个解码器。选择主视频流不会缩小需要检查的普通流集合；封面图不参与。每流返回 `Observed / EmptyAtEof / Unknown / Unsupported / BudgetExhausted` 及原因，保留原始 PTS、best-effort PTS、时间基和首个有效样本的整数偏移。

仅当所有普通流均为 Observed 或经真实 demux EOF 与 decoder drain 证明的 EmptyAtEof，并且至少有一个 Observed，报告才给出 `commonCandidate`。它是当前支持策略下，各流首个解码呈现/样本时间的最小值；后续逆序 PTS 仍可能更早，因此它不是全局时间最小值、可信裁剪区间或新的 TimelineOrigin。本 API 不修改既有原点、索引或 timelineRevision。

首批受检范围为 FFV1/MPEG4 视频及 Matroska PCM_S16LE 音频；实现的容器策略也识别 Matroska/WebM demuxer。AAC、Opus、MOV 音频 edit-list、一般 priming 和跨帧 skip 仍未建立支持证据。非零 initial padding、未确认的 packet/frame 对应关系等保留为 Unknown；`initial_padding == 0` 也不代表已审计所有容器纳秒级 CodecDelay 和量化组合。

音频的时间表达保持为：原始 `Timestamp + sampleOffset / sampleRate`。实现先约分实际 raw ticks/timeBase 与 offset/sampleRate 的分母，再调用一次核心 `subtractTimestamps(..., Exact)` 合并，不把样本偏移先舍入为毫秒。真实 `TimestampScale=1 ns`、原始 `PTS=1e9`、跳过 `17@48 kHz` 的夹具得到精确 `48017/48000 s`。无法按当前策略构造受支持的公共时间基，或最终数值溢出时，返回 Unknown 并保留未舍入的操作数。

整块丢弃后继续检查下一块时，累计丢弃样本数只用于证据；不会再次加到下一块自身的 PTS 上。缺失或相互矛盾的首帧原始时间不由 DTS、FPS、后续时间戳补造。错误、取消、源文件变化也不会转换成“空流成功”。

## 3. 真实 PCM lace 回归发现的边界问题

Matroska 的 DiscardPadding 属于整个 Block；一个 Block 可包含多个 lace。独立夹具写入合法的 `2 × 96` 个 48 kHz PCM 样本，明确声明固定 lacing、BlockDuration 和 padding，并逐样本核对源字节。当前宿主 FFmpeg 7.1.5 对两个 lace 包暴露相同的 skip side data。整个 Block 只应丢弃 96 个前导或末尾样本、仍有 96 个有效样本时，默认解码路径实际产出零帧。

本实现启用手动 skip，保留原始解码样本；带 skip 的暂定首样本必须核对同流后继包的物理 Block 位置，或走到真实 drained EOF。多个包共享 Block 位置、位置未知、或无法确认一包一帧关系时，保持 Unknown。这里没有声称已实现带 padding 的 lace；修复保证它不会被误报为完整空流或错误的首有效样本。合法非 laced 整块 skip、部分 skip、全丢弃真 EOF 仍有正例。

独立 Debug/Release 各检查 5 个文件、10 个手动解码帧、960 个精确 PCM 样本。记录见 [Debug](logs/p1-media-start-lace-debug.log)、[Release](logs/p1-media-start-lace-release.log)、[EBML/PCM 结构记录](logs/p1-media-start-lace-structure.json)、[验证清单](logs/p1-media-start-lace-verification.json)及[检查器源码副本](logs/p1-media-start-lace-inspector-source.txt)。FFmpeg 时长估计警告保留在对应 stderr 日志，未作为可信尾端证据。

## 4. 真实缺失和逆序 PTS 的生产回归

两种 FFV1/Matroska 夹具均保留作者给定的六张完整画面，编码 payload 与对照文件逐包一致，解码没有 corrupt 标记。异常来自真实容器结构；测试没有在生产 reader 返回后删除或修改时间字段。

| 夹具 | 原始和 best-effort PTS，时间基 1/1000 | 结构与核对 |
|---|---|---|
| 逆序 | 1000、1040、1020、1120、1160、1200 | 仅改变一个实际时间戳字节；无包 payload 改动或失效 CRC |
| 缺失 | 1000、1040、missing、1120、1160、1200 | 有限 Segment/Cluster，5 个 SimpleBlock、6 张画面；Xiph lace，显式 FlagLacing，无 DefaultDuration/BlockDuration 或陈旧索引/CRC |

生产 `IndexedVideoReader` 保留六帧的显示序号和原始时间证据，将异常标记为 Missing/Unavailable 或 Reversed/Unreliable，不跨异常补齐可靠区间。完整索引有时间异常时，`frameAtOrAfter` 拒绝时间查询；`locateFrame` 使用 `UnverifiedIndex` 原因回退，从头核对 FrameKey、epoch、像素证明后返回目标帧。反向和重复请求均验证，生产操作前后源文件字节一致。

独立检查器还记录 raw MPEG2/MPEG4 对照：MPEG2 的六个 original PTS 缺失，前五个 best-effort 由解码过程恢复，尾帧仍缺失；MPEG4 parser 恢复全部 PTS，不能计入缺失 PTS 覆盖。两个裸流仍在生产容器白名单之外。独立 Debug/Release 各观察 4 个文件、24 张解码画面，见 [Debug](logs/p1-media-start-adversarial-debug.log)、[Release](logs/p1-media-start-adversarial-release.log)和[原始验证清单](logs/p1-media-start-adversarial-verification.json)。该清单记录独立实验；生产集成结论来自下节 CTest。

## 5. 预算、回归修复和最终验证

默认预算为 32 个普通流、4096 个显式读取包、64 MiB 已接纳压缩 payload、1024 个解码帧，以及单个已接收原生帧的 256 MiB buffer 观察上限。包/帧计数聚合各流从头扫描的工作，包含其他流的包，但不包含会话打开、头部预检和 `find_stream_info` 内部工作。最后一个超预算包可能已由 FFmpeg 读入。预算耗尽保留部分报告，不提供共同候选。

`maxDecodedFrameBytes` 独立于既有 BGR 输出预算 `ReaderOptions::maxFrameBytes`。它检查 receive 后 AVFrame 持有的 buffer，不阻止此前分配，也不约束解码器内部内存或进程 RSS。测试同时检查过小原生预算返回 ResourceExhausted，以及 BGR 预算仅 1 字节时，未请求 BGR 输出的首呈现采集仍可成功。

审查后的现行测试还实际运行于修复前 CPP：**9 组通过、3 组失败、514 项检查，exit 1**。三组失败对应重复 lace padding、未约分实际 ticks 的纳秒时间基误拒、新原生预算未被旧实现采用。该比较使用“旧 CPP + 当前 public header/tests”，不是完整历史 checkout。修复后独立严格编译与测试为 **12 组全部通过、1156 项检查，exit 0**。

保存了[前失败日志](logs/p1-media-start-regression-before.log)、[后通过日志](logs/p1-media-start-regression-after.log)、[实际命令/退出码](logs/p1-media-start-regression-comparison.json)和[旧实现→当前实现补丁](logs/p1-media-start-regression-fix.patch)。在临时副本上反向应用补丁后，已核对恢复文件与旧 CPP 逐字节一致，SHA256 为 `37c7dd795be32d437f44495350ced65c0db6d3d4d28cf1889e5f89f118c3cb1c`。原始工作目录路径保留在实验记录中；源码和补丁可用于重新构建，不需要提交生成的媒体或二进制。

最终环境沿用 Debian 13、GCC 14.2、CMake 4.5.1、Ninja 1.13.2、FFmpeg 7.1.5 / OpenCV 4.10；[依赖证据](2026-12-08-p1-dependencies.md)记录版本与来源。严格警告及 Werror 保持启用，59 份源码/构建输入在最终矩阵前后 SHA256 一致，九条命令退出码全部为 0。

| 配置 | 结果 | 日志 |
|---|---|---|
| Debug | CTest 14/14，0 失败/跳过 | [configure](logs/p1-media-start-evidence-debug-configure.log)、[build](logs/p1-media-start-evidence-debug-build.log)、[CTest](logs/p1-media-start-evidence-debug-ctest.log) |
| Release | CTest 14/14，0 失败/跳过 | [configure](logs/p1-media-start-evidence-release-configure.log)、[build](logs/p1-media-start-evidence-release-build.log)、[CTest](logs/p1-media-start-evidence-release-ctest.log) |
| ASan/UBSan | CTest 12/12：core 2 项、media 10 项 | [configure](logs/p1-media-start-evidence-sanitizer-configure.log)、[build](logs/p1-media-start-evidence-sanitizer-build.log)、[CTest](logs/p1-media-start-evidence-sanitizer-ctest.log) |

每配置 `media.start_evidence` 为 12 组/1156 检查，扩展后的 `media.locate` 为 9 组/491 检查，既有 `media.frame_locator` 为 8 组/181 检查。原有核心、时间差、媒体探测/解码/元数据/异常输入/容器边界/时间轴/索引均回归。Sanitizer 关闭 bootstrap/dependency smoke，`ASAN_OPTIONS=detect_leaks=0`；LeakSanitizer 未验证，第三方共享库未重新插桩。

## 6. 剩余工作和依据

下一增量仍需建立共同原点采用及 revision 的证据规则、可信 EndOfMedia 时间，以及更一般的音频 priming/edit-list 处理。状态式预览 seek/read 游标、长录像性能与内存、Windows 11/MSVC/SDK 和固定 vcpkg 环境仍待实际验证。当前实现没有完成完整剪辑流程或 AT/PT 产品验收；43 项父任务口径不变，P1 工程子项为 10 DONE、5 BLOCKED、1 IN_PROGRESS。

容器语义核对使用 [RFC 9559 DiscardPadding](https://www.rfc-editor.org/rfc/rfc9559.html#section-5.1.3.5.7)、[laced frame 时间规则](https://www.rfc-editor.org/rfc/rfc9559.html#section-10.3.5)、[FFmpeg 7.1 Matroska demux 源码](https://ffmpeg.org/doxygen/7.1/matroskadec_8c_source.html)。[FFmpeg duration 估计源码](https://ffmpeg.org/doxygen/7.1/ffmpeg__dec_8c_source.html)说明正 duration 也可能来自补造，因此没有被提升为可信尾帧终点。参考资料说明规则与 API，项目通过结论来自以上实际运行记录。

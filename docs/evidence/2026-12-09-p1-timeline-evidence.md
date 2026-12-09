# P1 完整呈现最小值与 PCM 有效边界证据

- 日期：2026-12-09（Asia/Singapore）
- 任务：P1-T05-S04；本受限支持范围内的宿主工程子项完成，父 P1-T05 仍待 Windows 11 子项。
- 基准：[67437c4](https://github.com/ncut-d1z/auto-cut-game-video/commit/67437c450c6bceb5fd29be58b72e2bc824f4c339)，开工时本地、远端和工作区状态已核对。
- 实现版本：包含本记录、源码、测试和归档日志的同一提交；不填写不存在的自指提交号。
- [机器记录、限制及归档 SHA-256](2026-12-09-p1-timeline-evidence.json)

## 1. 本轮结果

新增 `collectTimelineEvidenceSnapshot`，完整核对有限 Matroska 的全部普通 FFV1 视频及受限 PCM S16LE 音频，取得每流有效呈现的最小值及 PCM 最大有效排除末时间。原生 Block、解复用包、实际解码帧必须逐项对应，所有普通流必须经过真实 demux EOF 和 decoder drain，才可能提供共同最小值。

`TimelineOrigin::revisedFromTimelineEvidence` 可将该事实采用为 `VerifiedPresentationMinimum`，并要求严格更新 timeline revision。`IndexedVideoReader::reopenWithAuditedOrigin` 为新 revision 建立独立 reader 和空索引，旧 reader 的位置、历史索引及帧身份保留。该状态只证明共同最小呈现时间，不授予单调时间查找、视频末边界或导出资格。

| 配置 | CTest | 新 `media.timeline_evidence` | configure / build / ctest |
|---|---:|---:|---|
| Debug | 18/18 | 10 组、346 检查 | 0 / 0 / 0 |
| Release | 18/18 | 10 组、346 检查 | 0 / 0 / 0 |
| ASan/UBSan | 16/16 | 10 组、346 检查 | 0 / 0 / 0 |

75 份源码/构建输入在最终矩阵运行前后 SHA-256 一致。原有 `media.end_boundary` 恰好也是 10 组、346 检查，属于独立旧测试，两者不能混为同一项。其他既有 core/media 测试均回归；Debug/Release 另含 bootstrap 和依赖 smoke。

实际环境仍为 Debian 13.7 x86_64、GCC 14.2.0、CMake 4.5.1、Ninja 1.13.0.git.kitware.jobserver-pipe-1、FFmpeg 7.1.5-0+deb13u1、OpenCV 4.10.0。ASan/UBSan 使用 `detect_leaks=0`，第三方共享库未重新插桩；LeakSanitizer 未验证。本记录没有 Windows 11/MSVC/SDK 或固定 Windows vcpkg 的运行证据。

## 2. 完整扫描的证据规则

### 原生事实与实际解码一一核对

新的 `inspectMatroskaTimeline` 是独立可选入口，保留既有 timing policy 和 video tail 接口的范围。它遍历有限单 Segment 的全部普通 A/V Block，记录真实 TrackNumber、物理序号、Block 元素位置、与 `AVPacket.pos` 对应的 Block.data、载荷长度、精确原生时间及样本丢弃字段。

原生记录先存入有预算的固定页；随后每个普通流使用独立只读会话从头解码，一次只持有一个 decoder。扫描器回调不通过同一个底层 FILE 重入 AVIO。解复用包必须按实际物理位置、类型、长度和原始时间找到且只找到一个原生 Block；每流只能绑定一个真实 TrackNumber，同一 TrackNumber 不能映射多个流；最终每个普通原生 Block 都必须恰好产生一个经过核对的解码帧。流编号加一不作为 TrackNumber。

帧必须保留 original PTS，best-effort 如存在必须一致，stream/frame time base 与原生时刻精确相等。缺失、矛盾、无法匹配的时间保持 `Unknown`。重复和逆序可以被完整观察并找到真实最小值，但继续记录 `FrameTimeIssue`；新原点不清除索引异常，不放宽 `frameAtOrAfter` 或局部 seek 的门槛。

普通 `ReferenceBlock` 可在完整从头解码后接受，因为本入口不授予随机访问资格；`ReferenceVirtual` 等未支持的呈现语义仍拒绝。视频尾端接口的独立限制保持原样。未知末视频 duration 不妨碍证明起点最小值，起点证明也不会替代末边界审计。

### 全部普通流与不可伪造句柄

选定主视频不会缩小扫描集合；普通音轨均参与，无音轨选择或静默丢流。空流、全样本丢弃流只有真实 EOF/drain 后才能成为 `EmptyAtEof`。全部普通流必须是完整或已证明为空，且至少存在一个有效呈现，才产生 `commonMinimum`；全部为空时没有候选。

`CollectedTimelineEvidence` 私有构造并共享只读报告，公开 DTO 展示副本不能被送回采用接口。采用时再次核对 source ID、当前 revision、原生路径/identity/size/mtime、容器和完整普通流集合，并从每流保留的 raw PTS、样本 offset/rate 重算最小值。数值相同仍要求更大的 revision，失败不改变原点或旧 reader。显式保留的历史对象没有被全进程撤销，当前 owner 应安装返回的新 reader。

### PCM 样本边界

PCM 当前限定为 unlaced、16-bit little-endian，原生及解码采样率、声道数、布局、载荷大小和样本数一致；原生 CodecDelay/TrackOffset/SeekPreRoll 为零，codec padding/delay 没有未验证语义。原生 DiscardPadding 必须精确对应本 Block 内、可由 uint32 skip 字段完整表达的样本数，packet/frame manual skip 必须一致。

有效区间直接按整数样本计算：

```text
[rawPTS + leadingSamples/sampleRate,
 rawPTS + (decodedSamples - trailingSamples)/sampleRate)
```

不先把样本偏移舍入到容器的毫秒时基。整 Block 丢弃不贡献起点或尾端。`maximumAudioEnd` 是全部有效区间排除末时间的最大值，不是最后物理包的末时间。`audioIntervalsNotOrdered` 表示后续有效区间起点早于先前最大末时间，可以由逆序或重叠引起，不把不相交的逆序区间声称为已证实重叠。

RFC 9559 的 [BlockDuration](https://www.rfc-editor.org/rfc/rfc9559.html#section-5.1.3.5.3) 和 [DiscardPadding](https://www.rfc-editor.org/rfc/rfc9559.html#section-5.1.3.5.7) 分别定义整个 Block 时长与应丢弃的静音数据。FFmpeg 7.1 的 [Matroska demuxer](https://ffmpeg.org/doxygen/7.1/matroskadec_8c_source.html) 将 duration 放入包，而 [PCM decoder](https://ffmpeg.org/doxygen/7.1/libavcodec_2pcm_8c_source.html) 按载荷字节和样本格式计算样本数。本实现采用保守一致性规则：若存在显式音频 BlockDuration，它必须精确等于整个 PCM 样本数/采样率，然后再独立应用 padding。冲突流保持 `Unknown`；这不是把 RFC 描述为直接规定了冲突取舍算法。

## 3. 真实输入、负例及独立验证

| 实际用例 | 观测及实现结果 |
|---|---|
| 视频原始时间 1000、1040、1040、900、1160、1200 ms | 完整解码保留重复及逆序，最小值为后续 900 ms；采用后异常索引继续拒绝单调时间查询 |
| TrackNumber 9、17、31 的一视频双音轨 | 按物理 Block 绑定，三流共 14 帧；每流独立扫描累计 42 包，所有音轨参与共同最小值 |
| 两普通视频的既有多流夹具 | 无论显式选择哪个视频，共同原点和完整普通 A/V 集合不变 |
| 48 kHz、375000 ns padding | 精确为 18 样本；真实起点 `7603/8000` s、尾端 `7661/8000` s，毫秒与纳秒 time base 均验证 |
| PCM 包时间 1000、1200、1100、900 ms，第二包尾丢弃 18 样本 | 最大有效末时间来自第二包，为 `9613/8000` s；不被最后物理包覆盖 |
| 96 样本/48 kHz，显式音频 duration 1、2、3 ms | 独立解码三者均为 96 样本；本实现只有精确 2 ms 通过，1/3 ms 保持 Unknown |
| 首两帧原始 PTS 均为 1000 ms | 当前 FFmpeg 路径实际给出 1000、1075 ms；原生/解码冲突阻止采用 |
| Cluster Timestamp 后置 | 新 BlockGroup 夹具实际视频为 0、75、150、225、300、0 ms，音频均为 0；与原生时间不符而拒绝。属于推荐写入顺序偏离的压力负例 |
| missing PTS、padded lace、非整样本 padding、原生微小 delay、MPEG4/MOV | 按实际来源保留 Unknown/Unsupported，不从完整前缀或其他流补造共同最小值 |
| 恰好工作容量、少一个容量、取消、文件变更、旧 revision | 精确容量仍允许确认真 EOF；预算不足不产生 minimum；取消/冲突保留 Error；新 reader 拒绝旧 key |

独立夹具程序在 Debug/Release **各 15 个实际输入、198 个解码帧、2566 项检查**通过，每配置核对 859950 BGR 字节及 10368 PCM 样本；四条 compile/run 命令全部成功，九份夹具/检查器输入不变。独立 Fraction oracle 共 **136 项、0 差异**。见 [夹具验证](logs/p1-timeline-evidence-fixture-verification.json)、[Debug 原始输出](logs/p1-timeline-evidence-fixture-debug.jsonl)、[Release 原始输出](logs/p1-timeline-evidence-fixture-release.jsonl)、[精确算术 oracle](logs/p1-timeline-evidence-fixture-oracle.json)。

原生结构探针另有 **39 输入、156 次调用、885 检查**，21 qualified、17 unknown、1 malformed；六命令成功。原有两个 native 入口在 21 个输入上的结果、原因及读取计数与基线逐字节相同。这是结构证据，不冒充解码覆盖。见 [原生验证](logs/p1-timeline-evidence-native-verification.json) 和 [归档索引](logs/p1-timeline-evidence-native-archive-index.json)。

另一个独立 PCM duration 实验有 **8 个实际输入、16 次解码、74 检查**：显式 1/2/3/2000 ms 不改变 96 样本载荷；带 18 样本尾 padding 时，完整 2 ms 和裁后 1.625 ms 声明都会得到 manual 96/自动 78 样本，证明 decoder 成功不能替代声明一致性。见 [实验记录](logs/p1-timeline-evidence-pcm-duration-verification.json) 和 [归档索引](logs/p1-timeline-evidence-pcm-duration-archive-index.json)。

## 4. 运行记录与资源口径

- [最终九条命令及退出码](logs/p1-timeline-evidence-commands.json)、[验证脚本](logs/p1-timeline-evidence-matrix-runner.py.txt)、[75 项源码快照](logs/p1-timeline-evidence-source-snapshot.json)。
- [Debug CTest](logs/p1-timeline-evidence-debug-ctest.log)、[Release CTest](logs/p1-timeline-evidence-release-ctest.log)、[ASan/UBSan CTest](logs/p1-timeline-evidence-sanitizer-ctest.log)。
- [首次集成失败](logs/p1-timeline-evidence-integration-01-ctest.log)、[独立观测](logs/p1-timeline-evidence-review-observation.log)、[修正后集成](logs/p1-timeline-evidence-integration-02-ctest.log)、[根归档索引](logs/p1-timeline-evidence-archive-index.json)。

首次新增测试构建成功，运行为 8/9 组、275 检查；失败原因是测试假定首个重复原始 PTS 会原样进入 FFmpeg，而实际为 1075 ms。改用确实保留的重复位置作为正例，并保留原输入为 Unknown 负例；这不是一次旧生产代码红绿修复。复跑新增十组 346 检查全部通过，之后重新运行上述完整三配置矩阵。独立工具曾有第三方头 `-I`/路径配置问题和夹具 optional 表达式的 GCC 警告，修正命令或夹具后通过，未关闭严格警告，原始记录保留。

原生元数据按 256 条固定页存放，显式页分配默认最多 64 MiB/100 万条；普通流最多 32 条。完整扫描默认累计最多 100 万包、4 GiB 压缩载荷、100 万解码帧，单 native AVFrame 缓冲观察上限 256 MiB。跨流独立扫描会累计重复读取的其他流包，计数不冒充单遍成本。恰好耗尽容量时允许额外一次未接纳 read/receive 以判断真实 EOF；frame 缓冲上限在 receive 后检查。

原生扫描仍另限 1048576 次头检查、64 MiB 实际读取及 4096 轨，恢复借用 FILE 位置。上述计数不约束全部探测 I/O、FFmpeg 内部预读/分配、临时库内存或进程 RSS；未认证所有编码载荷/CRC，也没有长录像性能结论。

## 5. 状态和后续工作

本轮结合已保留的精确查找、验证后局部 seek/从头回退、真实缺失/重复/逆序 PTS、原生视频末边界与本次全部流最小值/PCM 尾端，满足 ROADMAP 对 P1-T05-S04 的宿主工程完成条件，状态改为 **DONE**。16 项工程子项为 **11 DONE、5 BLOCKED**；P1-T05 父任务仍为 IN_PROGRESS，S05 的真实 Windows 11 条件未满足。43 项稳定父任务、P1～P8 的 0/40 口径和完整 AT/OP 门禁不变。

四份冻结规范与 `6996d35` 逐字节相同。更广 MP4/MOV、AAC/Opus、复杂 priming、容器/codec 尾端继续通过后续兼容和导出支持矩阵补证，当前明确 Unknown/Unsupported；不把受限工程完成说成完整软件支持。下一可执行工作为 P1-T06 的基础 probe/decode 基准与性能遥测，按既有协议隔离宿主工程实现与 Windows 11 采证。

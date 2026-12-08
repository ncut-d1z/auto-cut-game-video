# P1 共同原点候选、顺序索引与从头重放证据（2026-12-08）

## 1. 版本与范围

本增量基于已推送并回读 27 个改动 blob 的 [460c139](https://github.com/ncut-d1z/auto-cut-game-video/commit/460c13903d7ff5d0dd4915792ca111eb2404be1a)，完成 P1-T05-S02/S03 的宿主实现与验证。实现版本为包含本文、索引和重放模块的同一提交；[机器记录](2026-12-08-p1-media-indexed.json)保存最终 47 份源码及构建输入的 SHA256、实际命令和日志哈希。四份 DF-01 规范与冻结提交 6996d35 逐字节相同。

前一增量已经验证精确跨时基时间差，本次使用该运算生成相对于共同原点候选的时间。只有 Unknown 和 Provisional 两种原点状态；本次没有建立可信音视频共同原点、最终 EndOfMedia 边界或加速随机 seek 的完成证据。

## 2. 实现行为

### 共同原点与修订

`TimelineOrigin` 精确比较容器起点和全部普通音视频流的起点，排除封面图与非音视频流。它保留所选原始 Timestamp、来源和候选计数；默认视频、显式选择的视频和将来导出时的音轨选择不决定原点。起点相同时优先容器，否则按流编号稳定选择。元数据不足时保持 Unknown，有候选也只记为 Provisional。

原点修订要求相同 sourceId，以及元数据携带且严格递增的 timelineRevision。相对时间先精确相减再舍入，不先把两个值各自压成毫秒；计算成功不会将候选升级为可信剪辑边界。

### 有预算的顺序元数据索引

`FrameIndexStore` 以 256 条记录为一页，保存全局 displayIndex、原始与 best-effort PTS、时间基、生产者质量、额外的索引质量、format epoch 和 duration hint，不保存帧像素。默认页分配预算为 64 MiB，同时有 1,000,000 条记录上限；实际先触及的限制生效。字节预算包括页内记录容量及页链接，不包括索引对象、单份 sourceId、分配器开销和调用方缓冲，不是整个进程的 RSS 承诺。

索引要求源、流、修订一致且 displayIndex 从 0 连续增加。缺失、生产者不可靠、相互冲突、重复及逆序时间戳分别保留诊断。已知时间的高水位不会因缺失或逆序而降低，避免在一次倒退之后把仍然落后的时间重新视为正常。生产者的原始 FrameKey 保持不变；调用方通过索引记录的 timeStatus 与 issues 获取额外检查结果。

只有紧邻的两个起点均可靠且严格递增时，后帧起点才填入前帧的半开 endExclusive。索引不会跨越缺失帧补边界，EOF 也不把 duration hint 或 FPS 变成可信末端。追加的校验和分配均在提交记录之前完成，失败不改变已接受前缀或上一帧末端。页析构逐页解除链接，查询使用常量空间的页位置提示；向前遍历不必重复从第一页定位，任意反向查询仍可能线性走过多页。

### 顺序解码与独立重放

`IndexedVideoReader` 在帧元数据成功入索引后才将真实 BGR 帧交给调用方。预算耗尽、取消或读取错误会结束该顺序会话并释放其解码资源，已接受的索引前缀仍可查询和重放。EOF 只表示已接受帧计数与扫描完成相符，不表示末帧显示结束时间已经确定。

`replayFrame` 以已接受的完整 FrameKey 为目标，另开相同源和有效视频流的顺序读取器，从头解码。它逐帧对照索引中的原始帧键和 format epoch，找到目标 displayIndex 后返回实际画面；两个相同 PTS 的帧仍按不同全局帧序号区分。缺少/越界索引返回 InvalidArgument，源/流/修订/原始键不一致返回 Conflict。重放取消不改变原顺序会话的位置或索引。

重放前、重新打开后及成功返回前均核对相关源快照信息，包含原生文件身份、大小和修改时间。已变化且随后损坏的源优先报告 Conflict，不以新文件的容器错误掩盖旧索引失效。这是源快照一致性检查，不是密码学内容认证。索引及重放采用单工作线程所有权，包括 const 查询；并发调用需要独立会话或外部同步。当前定位为从头重放基准，长录像延迟及快速随机访问仍需后续实现和测量。

## 3. 真实媒体与异常覆盖

新增夹具通过 FFmpeg C API 生成文件，生产模块读取前先用独立 demux/CPU decode 核对实际时间戳及像素标识。CFR、VFR、B 帧和显式选择多视频流均通过完整画面及全局帧身份检查。重复/负 PTS 夹具的时间基为 1/1000：

| 类型 | 独立检查到的 PTS | 本次结论 |
|---|---|---|
| 重复 | 1000, 1040, 1040, 1080, 1120, 1160 | 真实保留；首像素标识分别为 0, 29, 58, 87, 116, 145，相同 PTS 的不同画面重放正确 |
| 负数 | -40, 0, 40, 80 | 真实保留；未逐帧截为零 |
| 缺失 | 请求中的缺失值被 muxer 补为 1001 | 不计为真实缺失 PTS 媒体覆盖 |
| 逆序 | 请求 1040 → 1020 被 muxer 拒绝 | 不计为真实逆序 PTS 媒体覆盖 |

[探索日志](logs/p1-media-indexed-feasibility.log)与[实验驱动源文件](logs/p1-media-indexed-feasibility-source.txt)保留上述生成限制。后两种异常的索引逻辑由显式构造的元数据单元测试覆盖，不能替代真实媒体集成证据。最终回归没有将生成失败记作跳过或通过；实际纳入的真实夹具均成功生成并通过独立检查。

## 4. 实际发现的回归与修复

首轮 CMake 全量为 10/11 通过，indexed reader 为 8 组通过、1 组失败、701 项检查。包装层在 open 时要求索引预算为正，和底层 store 允许空容量的契约不一致；[原始失败日志](logs/p1-media-indexed-before-capacity-fix.log)保留这一结果。

修复移除了包装层单独的正数预检。`{maxBytes=0,maxRecords=0}` 和不足一页的 `{1,1}` 均可打开空索引，在第一帧入索引时明确返回 ResourceExhausted，不返回未接受的帧或记录。已接受前缀的预算失败回放也有回归。最终测试另外新增显式 video 0/1 选择在重放时仍被保留的正例，因此最终 10 组版本与首轮 9 组版本分别记录。

独立源码审查核对了追加失败事务性、时间高水位、修订绑定、独立重放、终态资源释放和原生快照转换；未发现确定阻断问题。Windows 分支的源码审查不代替 Windows 构建运行。

## 5. 最终验证结果

环境为 Debian 13 x86_64、GCC 14.2、CMake 4.5.1、Ninja 1.13.2、实际 FFmpeg 7.1.5 / OpenCV 4.10，依赖来源见[依赖证据](2026-12-08-p1-dependencies.md)。项目严格警告与 Werror 保持启用。最终九条 configure/build/CTest 命令全部退出 0，47 份源码及构建输入在验证前后未改变。

| 配置 | 结果 | 日志 |
|---|---|---|
| Debug | CTest 11/11，0 失败/跳过 | [configure](logs/p1-media-indexed-debug-configure.log)、[build](logs/p1-media-indexed-debug-build.log)、[CTest](logs/p1-media-indexed-debug-ctest.log) |
| Release | CTest 11/11，0 失败/跳过 | [configure](logs/p1-media-indexed-release-configure.log)、[build](logs/p1-media-indexed-release-build.log)、[CTest](logs/p1-media-indexed-release-ctest.log) |
| ASan/UBSan | CTest 9/9：2 个 core 和 7 个 media，0 失败/跳过 | [configure](logs/p1-media-indexed-sanitizer-configure.log)、[build](logs/p1-media-indexed-sanitizer-build.log)、[CTest](logs/p1-media-indexed-sanitizer-ctest.log) |

| 测试程序 | 最终每次运行 |
|---|---:|
| core.contracts | 6 组，196,788 项检查 |
| core.time_difference | 6 组，858 项检查 |
| media.probe | 3 组，45 项检查 |
| media.decode | 9 组，640 项检查 |
| media.metadata | 5 组，396 项检查 |
| media.robustness | 5 组，342 项检查 |
| media.container_bounds | 10 组，9,256 项检查 |
| media.timeline | 8 组，147 项检查 |
| media.indexed_reader | 10 组，755 项检查 |

常规配置使用 portable-dev-media-debug/release，另显式指定宿主 OpenCV_DIR；构建使用 `--parallel 2`，CTest 使用 `--verbose`。Sanitizer 关闭 bootstrap 和 dependency smoke，构建全部剩余测试目标，CXX/link flags 为 `-fsanitize=address,undefined`，编译另加 `-fno-omit-frame-pointer`，执行：

```sh
ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest --test-dir build/portable-dev-media-sanitized --verbose --output-on-failure
```

完整参数及依赖路径记录在 JSON。项目和夹具代码受检查，宿主第三方共享库未重新插桩；LeakSanitizer 保持关闭，没有建立泄漏检查结论。前一检查点的独立 Fraction oracle 结果仍在[时间差证据](2026-12-08-p1-time-difference.md)，本次未重复计算该实验。

## 6. 任务状态与未完成范围

P1-T05-S02/S03 进入 DONE，P1 工程子项为 10/16 完成；父任务 P1-T05 仍为 IN_PROGRESS。S04 后续需建立可信共同原点及最终边界的证据规则，补音频 priming、真实缺失/逆序 PTS，以及随机 seek 后的身份确认和回退。原始时间戳及 duration hint 不自动升级为可信导出边界，不能以 FPS 补造时间。

Windows 11/MSVC/SDK、固定 Windows vcpkg 构建及长录像索引/重放性能未执行，S05 与平台门禁继续保留。此次没有 GUI、模板识别、音频导出或完整 AT/PT 验收结论，也没有更改冻结规范或 OP/AT 状态。

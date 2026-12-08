# P1 精确时间查找与可验证随机定位证据（2026-12-08）

## 1. 版本与范围

基于已同步的 [5a476cb](https://github.com/ncut-d1z/auto-cut-game-video/commit/5a476cb84ab97dbe7a402064212365e2bc9c6997)，本次推进 P1-T05-S04 的时间查找及随机定位部分。实现版本为包含本文与对应源码的同一提交；[机器记录](2026-12-08-p1-media-locate.json)提供 51 份最终源码/构建输入、九条实际命令和日志哈希。四份冻结规范与 6996d35 逐字节一致。

本检查点不编入并行开发的音视频首样本证据或真实缺失/逆序 PTS 辅助器；它们另行验证和提交。P1-T05-S04 保持 IN_PROGRESS，可信共同原点和最终帧时间边界仍未知。

## 2. 时间到帧的精确解析

`frameAtOrAfter` 接受原始源 Timestamp，查找首个起点不早于请求时间的帧，即精确有理数 ceil。它不先换算成浮点秒或整数毫秒，不把暂定原点隐式加回请求，也不是包含区间或最近帧查询。早于首帧的请求返回首帧；等于末帧起点可返回末帧；晚于末帧起点返回 TimestampUnreliable，不根据 duration hint 猜测 EOF 时间。

查找只允许完整、非空、全序列无时间戳异常的索引。缺失、重复、逆序或不完整扫描不能用时间值唯一定位。它顺序读取有界元数据，不复制完整索引；本次没有建立其随机查询耗时上限。返回的 FrameKey 仍须在读取实际图像时检查源快照。

## 3. 随机定位、证明与回退

`IndexedVideoReader` 在接受每帧时增加固定大小的 SHA-256 证明和随机访问候选信息。证明包含 BGR 像素、尺寸、stride、SAR 的存在性及分数，以及像素格式、矩阵、范围、原色、传递与色度位置来源；使用固定大端整数及长度分隔字符串，不哈希 C++ 对象布局。哈希每处理 1 MiB 检查取消。索引依旧不保存像素，页预算包含新增的固定记录字段。

`locateFrame` 使用独立会话，不改变原顺序扫描的位置。局部定位的前提为：完整索引、全部原始 PTS 可靠且严格有序、所有帧有证明、格式 epoch 全程为 1。每条记录保存不晚于自身的最近 key-frame 候选。该标志只提供尝试位置，不能单独证明 GOP 可独立解码。

实现使用显式视频流时间基调用 `avformat_seek_file`，约束定位不晚于候选时间，随后调用 `avcodec_flush_buffers` 并清理包、帧、转换器及局部时间状态。局部解码帧的全局 displayIndex 保持未知。首帧先查完整索引，再严格核对原始帧键，不能把 ceil 的邻近结果当精确匹配；随后每帧均检查键、epoch 和像素/格式证明，全部一致后才给目标帧赋已验证的全局身份。

无法定位、无法对齐、缺少完整证据或局部预算耗尽时，销毁尝试会话并重新从头打开。原有 `replayFrame` 和这条回退路径也校验同样的 SHA-256 证明。Cancelled 和源快照 Conflict 直接返回，不被回退掩盖。

默认局部尝试上限为 512 个成功产出的 BGR 帧，零预算立即回退；该预算不限制随后从头重放的完整前缀。`LocatedFrame.decodedFrames` 包含已放弃尝试及回退成功产出的 BGR 帧，不包含 FFmpeg stream-info 探测、失败转换、全部解码器内部工作或 I/O。它不能单独证明端到端加速。该 API 是独立取帧接口，状态式预览 seek/read 游标仍待实现。

## 4. 实际验证

环境沿用 Debian 13 x86_64、GCC 14.2、CMake 4.5.1、Ninja 1.13.2、FFmpeg 7.1.5 / OpenCV 4.10，详见[依赖证据](2026-12-08-p1-dependencies.md)。严格警告和 Werror 保持启用。最终验证前后 51 份源码及构建输入的 SHA256 一致，九条命令退出码全部为 0。

| 配置 | 结果 | 日志 |
|---|---|---|
| Debug | CTest 13/13，0 失败/跳过 | [configure](logs/p1-media-locate-debug-configure.log)、[build](logs/p1-media-locate-debug-build.log)、[CTest](logs/p1-media-locate-debug-ctest.log) |
| Release | CTest 13/13，0 失败/跳过 | [configure](logs/p1-media-locate-release-configure.log)、[build](logs/p1-media-locate-release-build.log)、[CTest](logs/p1-media-locate-release-ctest.log) |
| ASan/UBSan | CTest 11/11：core 2 项、media 9 项 | [configure](logs/p1-media-locate-sanitizer-configure.log)、[build](logs/p1-media-locate-sanitizer-build.log)、[CTest](logs/p1-media-locate-sanitizer-ctest.log) |

新增 `media.frame_locator` 每配置 8 组、181 项检查；`media.locate` 每配置 7 组、391 项检查。已有 core、时间差、probe、decode、metadata、robustness、container_bounds、timeline 和 indexed_reader 均回归通过。

每个新多 GOP 夹具由 C API 编码 16 张已知画面；FFV1 使用 GOP 4，MPEG4 B 帧使用 GOP 6。测试从独立作者数据检查完整 BGR 像素及 PTS，再与完整顺序结果比较。

| 真实夹具 | 每配置实际结果 |
|---|---|
| FFV1 CFR | 6 次非零候选位置请求全部通过局部定位，成功产出的 BGR 帧数少于从头前缀 |
| FFV1 VFR | 6 次非零候选位置请求全部通过局部定位，原始不等间隔 PTS 与画面一致 |
| MPEG4 B 帧 | 6 次请求中 5 次随机定位、1 次从头重放，均返回正确显示帧，包括排空后的尾部帧 |

另外检查反向及重复请求、真实 VFR 时间 ceil、未知尾区间拒绝、零/一帧局部预算的明确回退、诚实累计尝试帧数、building/cancelled 索引前缀、独立取消、真实重复 PTS 的从头识别、被篡改目标键和源快照变更。生产操作前后源文件字节一致。

Sanitizer 关闭 bootstrap 和 dependency smoke，使用 `-fsanitize=address,undefined` 与 `-fno-omit-frame-pointer`，执行完整剩余 CTest。`ASAN_OPTIONS=detect_leaks=0`，未验证 LeakSanitizer；宿主第三方共享库未重新插桩。

## 5. 保留的边界与参考

本轮未将 decoder duration、packet duration 或容器总时长提升为可信尾帧边界。FFmpeg 7.1 的 `video_duration_estimate` 源码说明 libavformat 可能补造未提供的帧时长，且无法可靠区分它与容器提供的时长。因此可信尾端需要单独的证据规则，不能仅检查 duration 为正。

API 核对使用 [FFmpeg 7.1 demux/seek 文档](https://ffmpeg.org/doxygen/7.1/group__lavf__decoding.html)、[codec flush 文档](https://ffmpeg.org/doxygen/7.1/group__lavc__misc.html)与[视频 duration 估计源码](https://ffmpeg.org/doxygen/7.1/ffmpeg__dec_8c_source.html)。它们说明 API 行为；项目实际通过结论只来自本次日志。

Windows 11/MSVC/SDK、固定 Windows vcpkg、长录像定位耗时、可信共同原点/音频 priming、最终 EndOfMedia 时间及完整 AT/PT 验收未完成。P1 工程子项统计仍为 10 DONE、5 BLOCKED、1 IN_PROGRESS，稳定父任务数仍为 43。

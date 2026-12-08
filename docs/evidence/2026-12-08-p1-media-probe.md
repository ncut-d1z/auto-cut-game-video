# P1 本地只读媒体探测证据（2026-12-08）

## 1. 实现和同步基准

从已推送并回读核验的 [8dfb8ed](https://github.com/ncut-d1z/auto-cut-game-video/commit/8dfb8ed06e2f741ab438bd3c27ccf829fe6be49e) 开始此独立增量。实现版本为包含本文件和源码的同一提交，[机器记录](2026-12-08-p1-media-probe.json) 保存实际输入源码、构建/测试命令及日志哈希。四份 DF-01 文档保持冻结；当前新增的是 P1-T04-S01 的代码与局部证据。

`acgv_media` 增加 `probeMedia`：本地普通文件只读句柄、独立 custom AVIO、MP4/Matroska/WebM demux 白名单、拒绝外部资源打开、取消与原始 FFmpeg 错误码、文件身份/大小/修改时间核对。Windows 分支使用 Unicode 原生路径，并限制远程/设备路径；该分支尚未实际运行。基础流盘点保留 stream index、媒体类型、codec 名称、时间基、可选 PTS/duration、尺寸、SAR、音频采样率/声道数及 disposition，不选 attached picture 作为普通主视频。显式选流必须存在且为普通视频流。

本增量只有探测的公共头和构建目标。顺序解码、完整显示/色彩/音频布局元数据、索引、seek 和 EOF 边界后续独立补充，不能从探测通过推断这些能力已经完成。

## 2. 环境与执行

实际环境和依赖沿用 [依赖证据](2026-12-08-p1-dependencies.md)：Debian 13 x86_64、GCC 14.2.0、CMake 4.5.1、Ninja 1.13.2、FFmpeg 7.1.5、OpenCV 4.10。使用准备脚本生成的 pkg-config 环境；新增 `portable-dev-media-debug/release` 与 `ACGV_BUILD_MEDIA` 开关。媒体库只依赖 core/FFmpeg，OpenCV 仍由单独 smoke 使用。

```sh
. artifacts/host-dependencies/environment.sh
cmake --preset portable-dev-media-debug \
  -DOpenCV_DIR="$ACGV_HOST_DEPENDENCY_PREFIX/lib/x86_64-linux-gnu/cmake/opencv4"
cmake --build --preset portable-dev-media-debug --parallel 2
ctest --preset portable-dev-media-debug --verbose
```

Release 使用对应 `portable-dev-media-release`。拆分探测/解码头文件后又执行了必要的增量构建及同配置测试，保存最终输入的实际日志。所有命令退出码 0，严格警告设置保持。

| 配置 | CTest | `media.probe` 运行期结果 | 日志 |
|---|---|---|---|
| Debug | 4/4 PASS，无失败/跳过 | 3/3 组，45 项检查 | [configure](logs/p1-media-probe-debug-configure.log)、[build](logs/p1-media-probe-debug-build.log)、[CTest](logs/p1-media-probe-debug-ctest.log) |
| Release | 4/4 PASS，无失败/跳过 | 3/3 组，45 项检查 | [configure](logs/p1-media-probe-release-configure.log)、[build](logs/p1-media-probe-release-build.log)、[CTest](logs/p1-media-probe-release-ctest.log) |

四项为既有 core、bootstrap、dependencies smoke 与新增 `media.probe`；相同测试在两配置执行。core 仍为 6 组、196,788 项运行期检查。

## 3. 夹具与覆盖

夹具由 C++ 直接调用 FFmpeg 编码/封装 API 生成，不调用 ffmpeg.exe、不读取用户录像。每次创建独立临时目录并在结束时清理；本次记录夹具定义源码哈希和独立 authoring 真值，未保留生成的媒体二进制。

| 测试组 | 实际输入与断言 |
|---|---|
| Matroska / FFV1 | BGR0、65×49、六帧 CFR、PTS 从 2000 ms 开始；中文/空格路径；ID/revision、实际文件大小、普通视频身份、尺寸/时间基/codec 及非零首 PTS；探测前后全部源字节相同 |
| MP4 / MPEG4 | 64×48、13 帧、I/B/B/P 模式；独立生成器实际观测 packet PTS/DTS 重排；同一组基础流信息与源文件字节核对 |
| 失败和取消 | 已请求取消 → Cancelled；零 decoderThreads 和不存在视频流编号 → InvalidArgument；空路径、缺失文件、非容器字节、URL 形态路径全部明确拒绝 |

首次集成暴露 `videoStreamIndex=99` 被忽略，修复后同负向检查通过；没有修改测试要求来放行错误选择。正常探测返回的容器 duration、start 和平均帧率均是提示值，未用其推算显示帧号或构造可靠媒体原点。

## 4. 尚未覆盖

Windows 11/MSVC/SDK、固定 Windows vcpkg pin、Windows Unicode/共享语义尚未运行。附图、多音轨/字幕/附件、异常显示矩阵与更多损坏容器没有在此三个组内验证，完整元数据和兼容性矩阵留在 P1-T04 后续子项。此检查点不声明顺序解码、seek、媒体边界或任何完整 AT/PT 通过；P1-T04 父任务保持 IN_PROGRESS。

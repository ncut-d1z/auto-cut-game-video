# P1 顺序解码与像素转换证据（2026-12-08）

## 1. 实现、版本与同步

从已推送并回读核验的 [074138f](https://github.com/ncut-d1z/auto-cut-game-video/commit/074138f3344d8e168254b7b77b8eebf3e89c038a) 继续 P1-T04-S02。实现版本为包含本文、reader 和最终测试的同一提交；[机器记录](2026-12-08-p1-media-decode.json) 给出编译输入/日志 SHA256 和实际命令。14 个编译输入在最终构建和测试前后完全一致。四份 DF-01 文档与冻结提交逐字节相同。

新增 `SequentialVideoReader` 通过 FFmpeg C API 顺序读取真实显示帧，保留 `FrameKey`、原始及 best-effort PTS、原时间基和从零开始的显示索引；不以 FPS 补造时间。每个返回帧独立持有只读 BGR8 像素，配置限制单帧输出分配，输入会话、解码器、包、帧和转换器均受 RAII 管理。只在实际 demux EOF、flush 与 decoder EOF 完成后返回 `EndOfStream`；取消/失败保留独立错误终态。解码器报告的 duration 仅是提示，不代表可靠媒体末边界。

保持原生像素栅格并记录有效 SAR、矩阵/范围、primaries/transfer/chroma 与 format epoch。此路径做样本格式、YUV 矩阵/范围和色度位置转换，不做通用色域或传递函数颜色管理；未知标签保持未知及诊断。当前未实现的 HDR/P3/线性传递、高位深、alpha、旋转/反射、裁切或交错组合明确拒绝；非 RGB 路径要求明确支持的矩阵与范围。实际拒绝/转换覆盖范围见下表，不将代码分支存在视为每一种格式都已测试。

## 2. 环境与构建

宿主/工具链/依赖与 [依赖证据](2026-12-08-p1-dependencies.md) 相同：Debian 13 x86_64、GCC 14.2.0、CMake 4.5.1、Ninja 1.13.2、FFmpeg 7.1.5、OpenCV 4.10。使用 `portable-dev-media-debug/release` 与相同固定宿主依赖前缀，保持 `-Werror`；未调整此前 MPEG4 像素容差。

```sh
. artifacts/host-dependencies/environment.sh
cmake --preset portable-dev-media-debug \
  -DOpenCV_DIR="$ACGV_HOST_DEPENDENCY_PREFIX/lib/x86_64-linux-gnu/cmake/opencv4"
cmake --build --preset portable-dev-media-debug --parallel 2
ctest --preset portable-dev-media-debug --verbose
```

Release 换用 `portable-dev-media-release`。所有配置、构建和测试命令退出码 0。

| 配置 | CTest | 媒体检查 | 日志 |
|---|---|---|---|
| Debug | 5/5 PASS，0 失败/跳过 | probe 3 组45检查；decode 9 组640检查 | [configure](logs/p1-media-decode-debug-configure.log)、[build](logs/p1-media-decode-debug-build.log)、[CTest](logs/p1-media-decode-debug-ctest.log) |
| Release | 5/5 PASS，0 失败/跳过 | 同上 | [configure](logs/p1-media-decode-release-configure.log)、[build](logs/p1-media-decode-release-build.log)、[CTest](logs/p1-media-decode-release-ctest.log) |
| ASan/UBSan | 2/2 媒体测试 PASS，0 失败 | 同一 probe/decode 测试 | [configure](logs/p1-media-decode-sanitizer-configure.log)、[build](logs/p1-media-decode-sanitizer-build.log)、[CTest](logs/p1-media-decode-sanitizer-ctest.log) |

五项完整 CTest 为 core、bootstrap、dependencies smoke、media probe、media decode；core 每次仍为 6 组196,788检查。Sanitizer 使用独立 Debug 构建目录，只启用 core/FFmpeg/media，关闭 OpenCV smoke 和 bootstrap，再构建并运行两个媒体测试：

```sh
cmake -S . -B build/portable-dev-media-sanitized -G Ninja \
  -DACGV_PORTABLE_DEV=ON -DACGV_BUILD_MEDIA=ON \
  -DACGV_BUILD_DEPENDENCY_SMOKE=OFF -DACGV_BUILD_BOOTSTRAP=OFF \
  -DBUILD_TESTING=ON -DACGV_WARNINGS_AS_ERRORS=ON \
  -DVCPKG_MANIFEST_MODE=OFF -DCMAKE_BUILD_TYPE=Debug \
  '-DCMAKE_CXX_FLAGS=-fsanitize=address,undefined -fno-omit-frame-pointer' \
  '-DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address,undefined'
cmake --build build/portable-dev-media-sanitized \
  --target acgv_media_probe_tests acgv_media_decode_tests --parallel 2
ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest --test-dir build/portable-dev-media-sanitized --verbose \
  --output-on-failure -R '^media[.]'
```

项目和夹具代码受 ASan/UBSan 检查，宿主第三方共享库未重新插桩。LeakSanitizer 因此前宿主 ptrace 限制关闭，本次不声称完成泄漏检查。

## 3. 真实夹具、修复和独立真值

全部输入为 C++ FFmpeg C API 临时生成，未调用 ffmpeg.exe、未使用用户录像。时间戳和像素在编码前由独立生成函数定义，结果不从 production reader 反推；每次执行独立清理临时文件。本次保存生成器与定义哈希，未保存媒体二进制副本。[夹具说明](../../tests/media/README.md) 列出精确时间表与容差。

| 测试 | 实际结果及意义 |
|---|---|
| FFV1 CFR / VFR | 65×49、CFR从2000ms开始；VFR为700/741/806/831/944/1001/1153ms。全部原始PTS、显示索引、时间基符合独立真值；每个BGR像素/通道精确一致 |
| MPEG4 B帧 / drain | 13帧、实际I/B/B/P包重排；显示顺序、原始PTS、真实解码数量及重复EOF正确；中性色度像素保持预先声明的±4容差 |
| 容器SAR回归 | 独立FFmpeg探测确认文件stream SAR=2/1、codecpar SAR=0/1；probe与frame均保留2/1，65×49原像素未伸缩。修复了仅查codecpar遗漏容器SAR的问题 |
| P3 / linear / PQ负向 | 独立探测先确认标签确实保存，再验证reader返回Unsupported；重复读取仍是错误，不能变成EOF。修复了未支持色彩标签静默成功的问题 |
| LEFT/CENTER色度位置对照 | 相同FFV1 YUV420P数据，仅标签不同；独立探测核对后，边缘192个BGR字节发生位置相关变化，远端恒色区完全一致。显式位置及转换flags避免快捷路径绕过位置设置；该对照不是完整色彩质量oracle |
| 缓冲与独立会话 | 两reader位置独立；已返回帧不被后续解码覆盖，销毁reader后仍可使用；完整解码前后源文件全部字节相同 |
| 取消/预算/源变化 | 已取消打开和中途取消返回Cancelled；正数但不足的预算返回ResourceExhausted，零预算返回InvalidArgument；Linux修改输入后返回Conflict，不消费过期索引/数据 |

审查还修复了“缺失PTS清空此前已知PTS”的检测缺口，并对有效frame/stream时间基不等价增加明确拒绝；这两类异常时间戳的真实媒体夹具尚未执行，保留到后续时间轴验证，不能算已通过。

## 4. 后续条件

P1-T04-S02 的首批顺序CPU解码/受限转换和上述合成回归已完成；P1-T04父任务保持IN_PROGRESS。下一项是S03完整流/显示/音频布局元数据及多流、附图、更多损坏/转换组合，然后P1-T05共同原点、索引、seek和可靠末边界。

Windows 11/MSVC/SDK、Windows Unicode/共享语义和固定Windows vcpkg构建尚未验证；源码API核对或Linux成功均不替代这些证据。尚未实现GUI、游戏模板检测服务、剪辑导出或完整AT/PT验收，也没有依据这些小夹具宣称真实录像性能或广泛分辨率兼容性达标。

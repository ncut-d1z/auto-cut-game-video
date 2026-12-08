# P1 媒体元数据与多流证据（2026-12-08）

## 1. 实现范围及版本

从已推送并回读核验的 [0c7a3e6](https://github.com/ncut-d1z/auto-cut-game-video/commit/0c7a3e6517707ffc7fbbafbb2c1fc074830a47e2) 继续 P1-T04-S03。实现版本为包含本文和元数据源码的同一提交；[机器记录](2026-12-08-p1-media-metadata.json) 保存10个编译输入、六份命令日志及四份冻结文档的 SHA256。最终 Debug/Release 验证前后这些编译输入未改变；四份 DF-01 文档与冻结提交逐字节相同。

`probeMedia` 和 reader 的 `info()` 现在返回容器及每条流的原始键值标签、codec ID/name、像素格式与位深、色彩标签、声道布局、原始显示矩阵及其来源、文件路径/原生身份/修改时间。保留未知信息，不从声道数猜扬声器位置，不把声明帧数或 duration 提示当作实际解码数量或可靠边界。原始标签按字节保存，不承诺为 UTF-8。

普通视频默认选择规则为最先出现的 DEFAULT 普通视频，否则第一条普通视频；显式流号必须是非附图视频。显示矩阵保留九个定点原值及库返回的角度提示；有限角度不证明任意矩阵可逆。当前 reader 对需要旋转/反射等归一化的输入明确返回 Unsupported，尚未实现该转换。

元数据复制有字节和记录数量预算，超限返回 ResourceExhausted，零预算返回 InvalidArgument，不能交付部分成功的清单。该预算覆盖结果值和文本，不代表 FFmpeg 内部分配或进程总内存上限。

## 2. 实际验证

环境与[依赖证据](2026-12-08-p1-dependencies.md)相同：Debian 13 x86_64、GCC 14.2.0、CMake 4.5.1、Ninja 1.13.2、实际 FFmpeg 7.1.5 / OpenCV 4.10。保持严格警告及 Werror。Windows 11 和固定 Windows vcpkg 版本未执行。

```sh
. artifacts/host-dependencies/environment.sh
cmake --preset portable-dev-media-debug \
  -DOpenCV_DIR="$ACGV_HOST_DEPENDENCY_PREFIX/lib/x86_64-linux-gnu/cmake/opencv4"
cmake --build --preset portable-dev-media-debug --parallel 2
ctest --preset portable-dev-media-debug --verbose
```

Release 使用对应 preset。六条命令退出码均为0，无跳过。

| 配置 | CTest | 元数据测试 | 日志 |
|---|---|---|---|
| Debug | 6/6 PASS | 5组396检查，0失败 | [configure](logs/p1-media-metadata-debug-configure.log)、[build](logs/p1-media-metadata-debug-build.log)、[CTest](logs/p1-media-metadata-debug-ctest.log) |
| Release | 6/6 PASS | 5组396检查，0失败 | [configure](logs/p1-media-metadata-release-configure.log)、[build](logs/p1-media-metadata-release-build.log)、[CTest](logs/p1-media-metadata-release-ctest.log) |

同轮 core 仍为6组196,788检查，probe为3组45检查，decode为9组640检查。此次尚未单独执行新增元数据代码的 sanitizer；此前结果仅适用于此前源码。

## 3. 独立真值与覆盖

媒体均由 C++ FFmpeg C API 生成并在测试后清理，不下载媒体，不调用 ffmpeg.exe，不读取用户录像。生成器在编码前确定时间戳、流属性与像素；测试另用独立直接 demux 核对持久化结果，避免把 production 输出作为自己的真值。

| 场景 | 实际验证 |
|---|---|
| 六流 MKV | 两条不同尺寸/SAR/起点的视频、mono/stereo PCM、SRT、文本附件；容器/流标签、独立起点、流类型及原始身份/修改时间符合独立检查 |
| 默认与显式选流 | 第二条视频 DEFAULT、两条 DEFAULT、无 DEFAULT 三种情况；普通视频选择稳定，音频/字幕/附件不能成为解码视频 |
| PNG 封面 MP4 | 独立验证真正 ATTACHED_PIC disposition；封面纳入清单，但不成为默认或显式普通视频 |
| 90° 显示矩阵 | 九个原始定点值、来源及角度保留；reader 返回 Unsupported，不伪装成已旋转输出 |
| 元数据所有权与预算 | 结果可在会话结束后使用；字节/记录超限及零预算明确失败，无部分清单 |

实际 MKV PCM 记录了声道数量但 speaker order 为 unspecified，测试要求保留未知，不生成猜测的 mono/stereo mask。文本附件的 unknown-codec 和 MP4 封面的 timescale 诊断保留在日志中，没有静默跳过。PNG 封面的生成器曾发现 ATTACHED_PIC 与 DEFAULT 同时设置会被宿主 muxer 写成普通视频；最终夹具只设 ATTACHED_PIC，并在生产代码测试前验证实际 disposition。

## 4. 新发现及后续

并行扩展异常实验发现当前 reader 有两类需修复边界：65×49 的恰好9555字节 BGR预算会因解码器内部对齐到128×49而被错误拒绝；部分有限大小 MKV 及 faststart MP4 截断会被库返回为 EOF，而不是 DecodeError。另有等长损坏 MKV SimpleBlock 头导致提前 EOF 的样例，仅检查文件长度不足以发现。

上述实验不在本次六项通过的 CTest 范围内；记录失败并重新打开 P1-T04-S02，S03保持 IN_PROGRESS。下一增量将提交明确声明边界检查、预算修复及先红后绿的回归证据。合法 unknown-size 容器和任意压缩载荷完整性不能靠有限结构扫描全部证明，后续需明确检查范围。共同媒体原点、索引、seek 和可靠末帧边界仍属 P1-T05。

本次未执行真实 Windows 11、完整媒体兼容、GUI、模板检测、导出或完整 AT/PT 验收，也未改变冻结规范或 OP/AT 状态。

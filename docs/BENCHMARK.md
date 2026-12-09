# 基础媒体基准与性能遥测

`acgv_bench probe-decode` 是 P1-T06 的最小命令行基准，直接调用生产 `probeMedia` 和 `SequentialVideoReader`。它读取本地媒体、逐帧输出原生尺寸 BGR 缓冲、解码至真实 EOF，并记录时间、进程 CPU 与内存采样。此阶段不运行模板匹配、分析、音频解码、导出或 GPU 工作流。任务状态与实际验证以 [PROGRESS](PROGRESS.md) 和证据记录为准；本指南不替代冻结性能测试方案或 Windows 11 验收。

## 构建和运行

使用既有 [BUILDING](BUILDING.md) 工具链和媒体依赖。在真实 Windows 11 x64/MSVC 开发终端可执行以下候选流程；当前宿主执行证据不能替代这些原生运行：

```powershell
cmake --preset win11-x64-media-release -DACGV_BUILD_BENCHMARK=ON
cmake --build --preset win11-x64-media-release --parallel 2
ctest --preset win11-x64-media-release --output-on-failure
New-Item -ItemType Directory -Force artifacts\benchmark | Out-Null
.\build\win11-x64-media-release\acgv_bench_fixture.exe --output-dir artifacts\benchmark\fixtures
.\build\win11-x64-media-release\acgv_bench.exe probe-decode --input artifacts\benchmark\fixtures\R02-1280x720-ffv1.mkv --output-dir artifacts\benchmark\R02 --warmup 1 --repeats 5 --sample-ms 200 --threads 1
```

`ACGV_BUILD_BENCHMARK=ON` 要求 `ACGV_BUILD_MEDIA=ON`。默认关闭基准目标；开启后构建 `acgv_bench`，`BUILD_TESTING=ON` 时同时构建 `acgv_bench_fixture` 和相关 CTest。产品/基准运行不需要 Python 或外部 ffmpeg.exe。Windows 入口使用宽字符参数，不经系统 ANSI code page 转换媒体路径。

Linux 补充开发可在已按 BUILDING 配好依赖后，使用 `portable-dev-media-release` 并追加同一选项：

```bash
cmake --preset portable-dev-media-release -DACGV_BUILD_BENCHMARK=ON -DOpenCV_DIR="$OpenCV_DIR"
cmake --build --preset portable-dev-media-release --parallel 2
ctest --preset portable-dev-media-release --output-on-failure
mkdir -p artifacts/benchmark
build/portable-dev-media-release/acgv_bench_fixture --output-dir artifacts/benchmark/fixtures
build/portable-dev-media-release/acgv_bench probe-decode --input artifacts/benchmark/fixtures/R02-1280x720-ffv1.mkv --output-dir artifacts/benchmark/R02
```

每个输出目录必须尚不存在，父目录必须存在。重跑请选择新的目录名称；已存在的文件、目录和符号链接都被拒绝，源媒体始终只读。失败或取消会保留已创建目录与原始证据。正常完成退出 0；参数错误退出 2；运行错误退出 1；收到并处理取消退出 130。SIGINT/SIGTERM 只触发取消请求，实际媒体读取遵从现有 stop token 协议。

### 可配置参数

| 参数 | 默认值 | 有效范围及含义 |
|---|---:|---|
| `--input` | 必填 | 本地普通媒体文件 |
| `--output-dir` | 必填 | 新建的独立结果目录 |
| `--warmup` | 1 | 0～10；保留原始记录，排除于 measured 汇总 |
| `--repeats` | 5 | 1～100；低于 5 次不等同完成专项建议重复协议 |
| `--sample-ms` | 200 | 1～60000；实际时间戳和样本间隔保留，短任务可能没有周期样本 |
| `--threads` | 1 | 1～64；请求的 decoder thread limit，FFmpeg 实际 worker 数未单独暴露 |
| `--stream` | 自动选择 | 0～2147483647；显式普通视频流编号 |
| `--max-frame-bytes` | 268435456 | 1～9223372036854775807；沿用生产 reader 的受控单帧 BGR 分配上限，不是 RSS 预算 |

未知、重复、缺值或非法数值参数会失败。代码中的更大整数类型不扩大生产 reader 的合法预算范围。

## 输出和可复核口径

每个批次包含 `batch.json`，以及从 `run-0000` 起的逐次 `.json` 和 `.resources.jsonl`。默认 0000 为 warmup，0001～0005 为 measured。每行资源采样具有 run ID、顺序编号、begin/periodic/end 类型、单调时钟采集起止与中点、累计 user/kernel CPU、Working Set、OS 生命周期峰值及 Private Bytes 的实际值或缺测原因。

64 位帧数、字节数、PTS、文件身份和纳秒数采用十进制 JSON 字符串；浮点秒数与百分比为有限 JSON number。原始 PTS 连同有理时基保留，容器 duration/平均 FPS 仅为提示。未独立审计最终呈现末边界，因此已验证时长和 realtime factor 均为 null，不从 FPS 补造。

| 时间/资源字段 | 实际含义 |
|---|---|
| `probeSeconds` | 独立一次 `probeMedia`，包含其真实输入检查 |
| `openSeconds` | 打开新顺序 reader；该操作内部再次探测媒体 |
| `decodeAndConvertSeconds` | 整个 `readNext` 循环，含 demux、decode、BGR 转换、分配、源检查及调用方的小量计数 |
| `cleanupSeconds` | 释放 reader；没有执行的阶段为 null |
| `workloadWallSeconds` | 从 measured probe 开始至 reader 清理完成 |
| `wallSeconds` | 首尾资源采样中点差；CPU 差使用对应累计计数，采集起止范围界定端点近似误差 |
| `instrumentedEnvelopeSeconds` | 首样本开始至末样本结束的完整区间 |
| `cpu.*Nanoseconds` | 本进程全部线程 user/kernel 累积差，不含子进程；采样线程开销包含其中 |
| `coreEquivalentPercent` | CPU 秒 / 同窗墙钟秒 × 100%，可超过 100% |
| `normalizedPercent` | 核心等效百分比 / 报告中声明的系统逻辑处理器基数 |
| `sampledWorkingSetPeakBytes` | 本次采样实际观察到的进程 RSS/Working Set 最大值，可能漏掉短峰 |
| `osProcessLifetimePeakWorkingSetBytes` | OS 报告的整个进程生命周期高水位；不会按每次重复清零 |
| `sampled*TimeWeightedMean*` | 相邻有效样本之间按中点线性积分的时间加权均值，同时记录有效覆盖纳秒 |

CPU 基数明确为系统在线/活动逻辑处理器数，不冒充进程 affinity 或容器 CPU quota。物理 RAM 是系统报告值，不冒充进程/容器内存限制。Linux RSS 与 OS 高水位来自不同 API/时刻及精度，二者不强行排序。Linux Private Bytes 没有同口径实现时保留 null；Windows 候选代码使用 PrivateUsage，实际平台验证仍需另做。GPU、存储 IO、功耗/热状态、后台负载等未采集字段均带 null 和原因，不写成零。

输入哈希、预检和终检在单次计时之外，预读会影响文件缓存，不能把这些运行称为冷缓存测量。采样线程启动/退出与周期 JSONL 写入包含在 CPU/墙钟区间，末行资源与最终报告序列化在区间外；没有独立隔离或扣除仪器开销。短任务的 `noPeriodicSamples` 与 `shorterThanSamplingInterval` 用于解释峰值局限。

每轮复核实际源身份、大小、mtime，批次前后记录 SHA-256。只有 `outcome.status == "success"`、`postflight.sourceUnchanged == true`、全部请求运行完成时，汇总才可用于这个明确工作负载的比较；`summary.eligibleForComparison` 显式反映这一条件。`outcome.allRunsCompleted` 表示请求轮次均已进入终态记录（包括失败/取消），不能单独用作全部解码成功的判断；成功必须同时检查 `outcome.status`。失败、取消及未执行轮次分别计数；异常中断保留失败 manifest，可能只具有不完整原始采样。磁盘或内存完全耗尽时可能无法写齐记录，进程必须失败，不能据部分文件推断成功。

汇总仅包括成功的 measured runs，保留数量、最小值、中位数、最大值和 nearest-rank P95。五次时 P95 等于这五次的最大值，不能由此宣称长尾、长录像或热稳定性能。没有比较不同后端、功耗或 quality gates 的完整证据时，不声称资源效率最优或 BALANCED 已验证。

## 合成尺寸和独立验真

`acgv_bench_fixture` 复用已有 FFmpeg C API 夹具作者，默认每份 12 帧、间隔 40 ms、FFV1 lossless BGR0，生成如下五份输入及作者真值 manifest。基准入口显式使用最高 4096 像素/16 帧的作者上限；现有小夹具默认仍为 512 像素/16 帧。这里的 40 ms 是合成作者真值，不是解码器用 FPS 推导帧边界。

| ID | 尺寸 |
|---|---|
| R02 | 1280 × 720 |
| R05 | 1920 × 1080 |
| R07 | 2560 × 1440 |
| R10 | 3840 × 2160 |
| R14 | 1001 × 777 |

生成器支持 `--frames 1..16`；每份输出成功关闭后才写 complete manifest。失败留存 partial 文件，不补造完成状态。

分别运行五个输入，输出至同一父目录下的 R02/R05/R07/R10/R14 后，可用开发辅助脚本解析所有真实 JSON/JSONL、哈希实际输入，独立重算重复次数、PTS、字节计数、CPU 差值/百分比、采样峰和分位数：

```bash
python3 scripts/verify_probe_decode_benchmark.py --manifest artifacts/benchmark/fixtures/manifest.json --batch-root artifacts/benchmark --report artifacts/benchmark/verification.json
```

Python 仅用于开发验真，不是应用运行依赖。验真输出本身也使用新文件，避免覆盖先前结果。这个矩阵仅覆盖所列合成 codec/pixel format/尺寸/短长度；不能扩展为所有视频组合或 Windows 11 支持声明。

## 构建来源和证据留存

每个批次记录 configure 时的 Git 提交、是否 dirty、编译器/配置、实际 FFmpeg 版本和源码 census SHA。构建目录的 `benchmark-source-sha256.txt` 是按路径排序的 C++/CMake 输入哈希清单，必须连同该次结果归档；其字节 SHA-256 应等于 `build.sourceSnapshotSha256`。后续重新构建可能替换构建目录中的清单，因此不能只留下一个通用路径引用。dirty 构建不能冒称对应 Git 提交的原样二进制，需依靠实际 census 和源归档定位。

实际 Windows 11 采证还应运行既有 `scripts/Get-Windows11Environment.ps1`，保留真实 OS edition/release/build、MSVC/SDK、依赖和原生构建日志。当前 Windows 遥测候选实现不依靠兼容性版本查询断言 Windows 11，`osVersion` 缺测会明确记录。

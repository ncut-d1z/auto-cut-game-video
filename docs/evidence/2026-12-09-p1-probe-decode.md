# P1-T06-S01：基础媒体基准与性能遥测证据

- 日期：2026-12-09（Asia/Singapore）。
- 起点：已同步的 `b79e251`；开工登记 `102352d`；已验证代码检查点 [`4bb57dd`](https://github.com/ncut-d1z/auto-cut-game-video/commit/4bb57ddc38eb20790dd7abafd8282bfd0a36f688)。
- 当前结果：P1-T06-S01 的可用宿主工程合同完成；S02 真实 Windows 11 原生采证仍 BLOCKED，父 P1-T06 保持 IN_PROGRESS。
- 四份冻结规范与 `6996d35` 逐字节相同，未修改 DEC/FR/NFR、AT、OP 或 PT 门禁。
- [机器汇总](2026-12-09-p1-probe-decode.json)；[使用指南](../BENCHMARK.md)；[进度台账](../PROGRESS.md)。

## 1. 实现和边界

`acgv_bench probe-decode` 直接复用生产 `probeMedia`、`SequentialVideoReader`、本地只读 custom AVIO 和 BGR 转换。每轮新建 reader，保留独立 probe、reader open（内部再次 probe）、整个 readNext/转换循环及 cleanup 的实际时间；帧数取真实显示帧交付和 EOF 计数，不按平均 FPS 推算。

新增进程采样接口报告累计 user/kernel CPU、当前 RSS/Working Set、OS 进程生命周期峰值、Private Bytes 的实际值或缺测原因。原始 JSONL 带单调采集起止与中点。CPU 差值的墙钟窗口使用对应中点，保留非原子端点误差范围；过程内采样线程与周期 JSONL 写入开销纳入同窗，未独立估算或扣除仪器开销。采样峰值、时间加权均值与 OS 生命周期峰值分别保留。

`sha256SourceSnapshot` 复用生产原生只读打开与文件快照规则，对实际读取句柄和路径核对 identity/size/mtime，按原始大小有界读取，每块最多 64 KiB，支持取消。Linux 非阻塞打开和普通文件检查避免路径被替换为 FIFO 后卡在打开阶段；Windows 候选保留最终本地路径与共享限制。POSIX 快照检查不提供写锁，也不证明两次检查之间从未发生“修改后恢复内容及元数据”的写入；本次实际输入前后 SHA 均一致。

输出目录原子新建，已有文件、目录和 symlink 均拒绝覆盖。预热、失败、取消及未执行轮次分别记录；异常轮次尽量保留失败 manifest 与已有 partial 资源文件。未执行的阶段、无完整 CPU 端点或未取得的指标保持 null，不以零代替。64 位帧数/PTS/字节/纳秒值为精确十进制字符串，中文及特殊/非法 UTF-8 诊断路径有明确 JSON 编码规则。

本命令只测 CPU 视频探测、解码和 BGR 转换，不含模板匹配、音频解码、分析、导出或 GPU。已验证媒体最终时长和 realtime factor 保持 null；无 GPU、IO、功耗/热状态或后台负载数据时明确缺测，不能据此比较完整资源效率。

## 2. 固定源码与三配置回归

最终三配置在工作区干净的代码提交 `4bb57dd` 上 configure。构建清单记录 `clean-at-configure`，C++/CMake 的 **88 份输入**在 configure/build/CTest 及最终测量后字节一致。保存了各配置当次 `benchmark-source-sha256.txt`，其字节 SHA-256 均为：

```text
f52efcf23439a935df1f3e5fca0532810dbd7f1ec114e59cfaf6e932b1a1a635
```

| 配置 | CTest 结果 | 范围 |
|---|---:|---|
| Debug | 21/21 | core、bootstrap、媒体、依赖 smoke、诊断、基准 |
| Release | 21/21 | 同上，严格项目编译警告为错误 |
| ASan/UBSan | 19/19 | 关闭 bootstrap/依赖 smoke，保留 core、全部媒体、诊断和基准 |

九条 configure/build/ctest 命令全部退出 0。三配置均通过新增 `benchmark.probe_decode` 7 组/1,730 检查、`media.source_fingerprint` 5 组/95 检查、`diagnostics.process_metrics` 4 组/75 检查，以及全部既有媒体/时间线回归。LeakSanitizer 关闭未验证；宿主第三方共享库未重新插桩。测试数量包含本轮新增三项，不把它们混入此前完整呈现审计的 18/18、18/18、16/16 历史记录。

构建环境为 Debian 13 x86_64、GCC 14.2.0、CMake 4.5.1、Ninja 1.13.0.git.kitware.jobserver-pipe-1，FFmpeg 7.1.5 宿主依赖。OpenCV 4.10 的依赖 smoke 在对应完整构建中回归；probe-decode 本身不调用或链接 OpenCV，报告中据实为 N/A。详细命令、退出码、日志与源码清单在 [构建原始归档](p1-probe-decode-final-builds.json)，不是仅有文字结论。

## 3. Release 五尺寸重复矩阵

使用同一固定 Release 二进制和本地 C++ 生成器。每个输入 **12 帧 FFV1/BGR0**，作者 PTS 为 0～440 ms、间隔 40 ms；每种尺寸 **1 次保留的预热 + 5 次测量**，200 ms 资源采样，请求 decoder threads=1，完整原生尺寸逐帧解码。

共 5 个批次、30 次运行，实际解码 **360 帧**（其中 measured 300 帧）；全部真实 EOF、前后源校验和结果写入成功。保留 **65 份 batch/run/resource 原始文件**、229 条资源样本（169 条 periodic），独立脚本完成 **11,590 项检查**。输入及两个执行文件的前后 SHA 均一致。最终记录中的构建提交、Release 配置、clean 状态及 census 均经外部核对。

下表墙钟包含每轮 probe/open/readNext/cleanup 和上述仪器开销，单位秒；CPU 是累计 user+kernel 差。RSS 列是五次 measured 运行中采样峰值的最大值，单位 MiB，**不是受控分配预算或 OS 生命周期峰值**。

| ID | 输入尺寸 | 墙钟中位数 s | 墙钟 min～max s | 墙钟 P95 s | CPU 中位数 s | 最大采样 RSS MiB |
|---|---|---:|---:|---:|---:|---:|
| R02 | 1280 × 720 | 0.331006 | 0.326547～0.591291 | 0.591291 | 0.331422 | 29.74 |
| R05 | 1920 × 1080 | 0.755404 | 0.727092～1.009593 | 1.009593 | 0.756521 | 43.77 |
| R07 | 2560 × 1440 | 1.476252 | 1.326630～1.545402 | 1.545402 | 1.486530 | 64.21 |
| R10 | 3840 × 2160 | 3.378676 | 3.179465～3.397251 | 3.397251 | 3.359541 | 110.94 |
| R14 | 1001 × 777 | 0.291724 | 0.290436～0.316785 | 0.316785 | 0.292170 | 28.13 |

报告实际采集到的 CPU 型号为 `/proc/cpuinfo` 首个型号字段 AMD EPYC 9V74 80-Core Processor；归一化基数为本进程环境中 `sysconf(_SC_NPROCESSORS_ONLN)` 返回的 **9 个系统在线逻辑处理器**，不从型号名称推断可用核数，也不等同 affinity/cgroup quota。系统物理 RAM 报告为 10,451,402,752 字节，不能当作进程或容器可用内存额度。

全部原始结果、源 manifest、实际命令、独立验真结果和二进制指纹位于 [Release 原始归档](p1-probe-decode-release-raw.json)。每个归档项均有原路径、字节数、SHA-256 和原始 UTF-8 文本；生成的大媒体二进制不进入 Git。生成器可复现作者帧/像素/PTS 规则；每次新生成输入仍需记录其实际文件 SHA，不能将不同容器文件伪装成同一输入。

### 结果解释限制

这些是短合成 FFV1 工作负载的测量及采集链路验证，不是实际游戏录像、全 codec/尺寸组合、长录像或热稳定性能结论。预检与 SHA 预读影响文件缓存，不能称为 cold-cache 测试。每种只有五个 measured 样本，nearest-rank P95 就是五次中的最大值；全部波动保留，没有删除离群结果。200 ms 采样可能漏掉短内存尖峰。当前没有 Windows 11/MSVC/SDK 执行能力；GPU、Linux 同口径 Private Bytes、IO、功耗/热状态和后台负载未测字段仍为 null，并记录原因。

## 4. 独立故障与验真证据

- **进程指标：** 独立 getrusage 夹取检查单位与累计单调性，触碰 32 MiB 分配确认 RSS 响应，释放不重置 OS 生命周期峰值；不设置机器性能阈值。
- **源指纹：** empty、`abc` 和一百万个 `a` 的固定 SHA 已知答案，Unicode 媒体独立全缓冲对照，实际身份替换、同尺寸修改、增长/缩短/删除、目录、FIFO、设备与取消负例。
- **生成器：** 14 个 CLI 调用符合预期退出码；原有小作者限制保留，基准显式选择最高 4096 像素/16 帧。真实 RLIMIT_FSIZE=1024 写入失败退出 1，保留 partial 文件且无 complete manifest。
- **验真器：** 早期固定 Debug 二进制五尺寸数据的正例 11,435 检查通过；13 个篡改/拒绝场景覆盖错误哈希、遗漏 run、CPU 差值、内存均值、P95、错误整数/布尔类型、NaN、重复 JSON key、缺测理由、中点、已有报告和 FIFO。成功原始记录未被修改。这些与最终 Release 11,590 检查分列。
- **实际 SIGINT：** 观察到完整 begin 资源记录后才发信号，退出 130，batch/run 保留 cancelled、0 帧与 EOF=false；24 条完整样本保留。程序内终检未完成，SHA 为 null/sourceUnchanged=false；独立外部 SHA 确认源不变。
- **实际资源文件写失败：** RLIMIT_FSIZE=16384 并忽略 SIGXFSZ，实际命中 raw 写入错误；尽管交付 12 帧且 EOF=true，run 和 batch 仍 failed、退出 1。16 KiB partial raw 文件保留 34 条完整记录与截断末行，`rawFileComplete=false`。这是文件大小限制注入，不冒充物理磁盘耗尽测试。
- **CLI 整体：** 上述信号/写错、help、参数溢出和已有目录共 5 个实际进程场景、23/23 检查。API 集成另覆盖暖机/重复、预算失败、坏源、预取消、路径转义、64 位精度及不覆盖。

独立开发检查与初期失败保存在 [开发原始归档](p1-probe-decode-development.json)。初次 strict build 发现 JSON writer 缩进警告和新测试/生成器 include 目录缺失，已修复后重新构建；独立 fingerprint 临时编译命令误用普通 `-I` 引入第三方 FFmpeg 头文件触发其转换警告，保留该失败，后续以项目正确 SYSTEM include 的最终 CMake 全量结果为准。审查还修复了 source hash 普通 ifstream 打开路径、预算上限不符、异常尝试被误算为未执行、未测阶段写零等问题；最终代码没有降级既有警告或媒体契约。

## 5. 状态和后续

P1-T06-S01 → DONE。当前已定义 18 个 P1 工程子项为 **12 DONE / 6 BLOCKED / 0 IN_PROGRESS**；阻塞子项均保留真实 Windows 11 条件，不用宿主证据通过平台门禁。43 个稳定父任务和 P1～P8 的 0/40 软件任务完成统计不变，任何完整 AT/PT 或开放项均未因此关闭。

下一可独立推进的是 P2-T01 GameProfile schema、模板资产和校验；开工时仍按 ROADMAP 细分宿主工程与对应外部证据。四份冻结规范保持原样，当前代码、证据和进度按已授权的小提交及时同步。

# P1 资源边界与异常媒体修复证据（2026-12-08）

## 1. 版本、问题与修复

基于已推送并回读21个改动blob的 [4b30479](https://github.com/ncut-d1z/auto-cut-game-video/commit/4b304793eeba93bcca314b6ca5db72e0c6f89ef6)。本次实现版本为包含本文、容器检查和回归测试的同一提交；[机器记录](2026-12-08-p1-media-robustness.json)给出最终23个编译输入、命令、日志及冻结文档的SHA256。四份DF-01规范与冻结提交逐字节相同。

真实异常实验发现65×49的恰好9555字节BGR预算被错误用作解码器内部像素上限，FFV1对齐后的128×49缓冲因此失败。本次移除该错误关联，保留FFmpeg独立的解码安全默认和实际BGR尺寸/逐帧分配检查。0字节仍为InvalidArgument，9554字节仍为ResourceExhausted，9555字节现在可完整解码六帧。它不是进程或解码器总内存预算。

部分有限大小MKV、faststart MP4截断，以及同文件长度的MKV SimpleBlock头损坏，会被demuxer报告为提前EOF。本次在实际识别支持的容器后、find_stream_info前，借用只读原生FILE检查声明边界与受支持块头。调用前后核对源身份/大小/修改时间及取消；结束恢复原FILE逻辑位置，不修改AVIO缓存。发现矛盾返回带sourceId和container.declaredBounds上下文的DecodeError，不能伪装成正常EOF。

## 2. 明确的检查范围

| 部分 | 本次实现 |
|---|---|
| MP4/ISO BMFF | 顶层32/64位box、size=0及UUID头的长度/物理边界；不深入证明所有sample table或编码载荷 |
| 有限Matroska/WebM | EBML头、Segment、Tracks/TrackEntry、Cluster、BlockGroup的相关边界；TrackNumber、Block/SimpleBlock轨道VINT与保留位、fixed/Xiph/EBML lacing长度运算 |
| 轨道与重复Tracks | 有完整轨道清单时检查块引用；相同重复Tracks比较完整储存字节并复用首清单，不同副本明确失败 |
| unknown-size | 合法unknown-size Segment保持可读；扫描范围不完整或open-ended时保留明确诊断，不把到达物理EOF视为完整性证明 |
| 资源和取消 | 固定内存缓冲、有限轨道库存、头工作量/lacing/重复比较预算；每个读取块检查取消，成功/失败/取消恢复借用FILE位置 |

固定上限为1,048,576次头检查、1,048,576字节lacing头、4,096条轨道编号，以及64MiB累计重复Tracks比较位置（每位置读取两个副本）。比较缓冲为4096字节×2，不复制整个Tracks。超限返回ResourceExhausted；扫描不是恒定时间，成本与被检查的元素/头字节数有关，长录像启动成本和设备适配留待P1-T06/P6实测。

未检查的编码载荷、CRC、其他嵌套结构及时间轴完整性均不在成功报告范围内。对独立确认的纯编码载荷填0仍可解码出六帧的实验，也没有被错误登记为“全部损坏均可检出”。这些检查不提供内容认证，不会据此生成可靠末帧边界。

## 3. 失败记录和独立审查

四组最初回归实际为0组通过、4组失败、198项已执行检查；[原始失败日志](logs/p1-media-robustness-before-fix.log)保留精确预算误拒、有限MKV/faststart MP4截断及等长SimpleBlock坏头提前EOF。该日志来自较早四组测试版本；最终版本另外增加合法unknown-size正例，不混称两者源码相同。

损坏位置从每次完整夹具的独立FFmpeg packet inventory取得，没有硬编码以前的偏移。测试先核对完整控制文件的作者帧数和有限声明。该FFV1夹具的packet.pos指向Block的TrackNumber，位于编码数据之前；等长填0/255实际覆盖块头和部分载荷，不宣称它是单独的编码数据校验失败。所有生产探测/解码操作前后检查源文件字节不变。

首轮完整测试通过后，独立审查发现新检查无条件拒绝第二个Tracks的兼容错误。RFC9559将Tracks标为recurring，RFC8794允许同父内储存和语义相同的副本；原测试中“两个相同Tracks应失败”的期望也随规范核对一起纠正。新增合法正例在旧helper上实际失败，记录为8组通过/1组失败（[stdout](logs/p1-media-recurring-before-stdout.log)、[stderr](logs/p1-media-recurring-before-stderr.log)）。修复后检查完整原始字节，保留不同轨道/长度/同库存但CodecID不同等负例，并添加比较预算回归。首轮结果不作为修复后版本的证据；以下数据来自最后重新构建、源码稳定的一轮。

## 4. 最终运行结果

Debian13 x86_64、GCC14.2、CMake4.5.1、Ninja1.13.2、实际FFmpeg7.1.5/OpenCV4.10；环境详见[依赖证据](2026-12-08-p1-dependencies.md)。严格警告和Werror保持。最终九条配置/构建/测试命令退出码全部为0，23个编译输入在最终验证前后未改变。

| 配置 | 结果 | 日志 |
|---|---|---|
| Debug | CTest 8/8通过，0失败/跳过 | [configure](logs/p1-media-robustness-debug-configure.log)、[build](logs/p1-media-robustness-debug-build.log)、[CTest](logs/p1-media-robustness-debug-ctest.log) |
| Release | CTest 8/8通过，0失败/跳过 | [configure](logs/p1-media-robustness-release-configure.log)、[build](logs/p1-media-robustness-release-build.log)、[CTest](logs/p1-media-robustness-release-ctest.log) |
| ASan/UBSan | 五项媒体测试5/5通过，0失败/跳过 | [configure](logs/p1-media-robustness-sanitizer-configure.log)、[build](logs/p1-media-robustness-sanitizer-build.log)、[CTest](logs/p1-media-robustness-sanitizer-ctest.log) |

| 测试程序 | 最终每次运行 |
|---|---:|
| media.probe | 3组45检查 |
| media.decode | 9组640检查 |
| media.metadata | 5组396检查 |
| media.robustness | 5组342检查 |
| media.container_bounds | 10组9,256检查 |
| core.contracts（Debug/Release全套） | 6组196,788检查 |

常规命令为加载宿主环境后运行portable-dev-media-debug/release的configure、build --parallel 2和ctest --verbose，完整参数见JSON。Sanitizer沿用独立Debug构建目录，关闭bootstrap和OpenCV smoke，CXX/link flags为`-fsanitize=address,undefined`，编译另加`-fno-omit-frame-pointer`；构建五个媒体测试目标，使用：

```sh
ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest --test-dir build/portable-dev-media-sanitized --verbose \
  --output-on-failure -R '^media[.]'
```

项目/夹具代码受检查，宿主第三方共享库未重新插桩。LeakSanitizer因先前环境限制保持关闭，不宣称无泄漏。结构单元测试手工生成最小字节结构，不冒充可播放媒体；媒体集成仍通过FFmpeg C API生成实际文件并调用production模块。

## 5. 状态和来源

P1-T04-S02在具体回归修复后恢复DONE，S03的宿主元数据/兼容负向增量完成；父任务保持IN_PROGRESS，S04仍等真实Windows11。后续为P1-T05共同原点、顺序索引、seek和可靠末边界；重复/缺失PTS的真实夹具及广泛格式/尺寸矩阵仍需各自证据。未执行Windows11/MSVC/SDK、固定Windows vcpkg构建、真实游戏准确率/性能、GUI或导出；未更改OP/AT状态。

规范核对依据：[RFC9559 §10块头与lacing](https://www.rfc-editor.org/rfc/rfc9559.html#section-10)、[RFC9559 §5.1.4 Tracks](https://www.rfc-editor.org/rfc/rfc9559.html#section-5.1.4)、[RFC8794 §11.1.17相同重复元素](https://www.rfc-editor.org/rfc/rfc8794.html#section-11.1.17)。规范说明格式契约；实际通过结论只来自上述可复查的测试日志。

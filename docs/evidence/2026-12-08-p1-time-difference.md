# P1 精确时间差证据（2026-12-08）

## 范围和版本

基于已同步并回读的 [926ffa0](https://github.com/ncut-d1z/auto-cut-game-video/commit/926ffa086cafa4c54a91e039a4bad1dd25edbb94)，开始P1-T05-S01。实现版本为包含本文与源码的同一提交；[机器记录](2026-12-08-p1-time-difference.json)包含17个稳定输入、最终命令、oracle结果和日志哈希。四份DF-01冻结规范未改动。

新增 `subtractTimestamps(lhs, rhs, destination, rounding)`，计算两个原始有理数时间的完整差值，再换算到目标时基并且只舍入一次。不会先分别舍入成毫秒，也不会因两个极大操作数各自不能在目标int64 ticks内表示而提前拒绝本来可以抵消的结果。支持TowardZero、Floor、Ceil、NearestAwayFromZero和Exact；无效时基/舍入、Exact量化和最终越界均返回明确错误，零差值也不跳过参数校验。

标准uint32/uint64组成六个32位limb，容纳小于2^157的最大分子和小于2^93的最大分母；不依赖浮点、`__int128`或FFmpeg。原compare/rescale接口复用受检除法/舍入，因而重新执行了既有单测及独立oracle。Python脚本仅用于开发验证，产品无Python依赖。

## 实际运行

Debian13 x86_64、GCC14.2、CMake4.5.1、Ninja1.13.2，与此前宿主一致；严格警告和Werror保持。以下为core配置，不把它记作新版本完整媒体或Win11验证。

| 配置 | CTest | 新单测 | 独立任意精度对照 |
|---|---|---|---|
| Debug | 3/3，0失败/跳过 | 6组858检查 | 新差值107,333项/0差异；既有比较/换算72,000项/0差异 |
| Release | 3/3，0失败/跳过 | 同上 | 同上，两配置输入与结果哈希一致 |
| ASan/UBSan | 两项core测试2/2，0失败/跳过 | 同一实际core代码和新单测 | 未在此配置重复oracle |

原core单测仍为6组196,788检查。最终Debug/Release分别执行`cmake --preset portable-dev-debug/release`、对应build和verbose CTest；九条配置/构建/测试命令退出码全部为0。日志：[Debug configure](logs/p1-time-difference-debug-configure.log)、[build](logs/p1-time-difference-debug-build.log)、[CTest](logs/p1-time-difference-debug-ctest.log)；[Release configure](logs/p1-time-difference-release-configure.log)、[build](logs/p1-time-difference-release-build.log)、[CTest](logs/p1-time-difference-release-ctest.log)。

Sanitizer使用独立`build/portable-dev-time-sanitized`，media/smoke/bootstrap关闭，CXX/link flags为`-fsanitize=address,undefined`，编译另加`-fno-omit-frame-pointer`；`ASAN_OPTIONS=detect_leaks=0`、`UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1`。日志：[configure](logs/p1-time-difference-sanitizer-configure.log)、[build](logs/p1-time-difference-sanitizer-build.log)、[CTest](logs/p1-time-difference-sanitizer-ctest.log)。LeakSanitizer未验证。

## Oracle与限制

新脚本使用Python `fractions.Fraction` 独立计算真值，固定seed=20261208，覆盖全范围、等价与近邻抵消、极值格点、非法参数和舍入后的int64边界；不调用生产算法计算预期值。源码：[verify_time_difference.py](../../scripts/verify_time_difference.py)、[独立驱动](../../tests/tools/time_difference_oracle_driver.cpp)。完整严格编译/单测/新旧oracle命令及退出码：[Debug](logs/p1-time-difference-debug-oracle-commands.log)、[Release](logs/p1-time-difference-release-oracle-commands.log)。所有机器结果保存在同目录对应JSON。

本次只完成共同原点所需的精确差值基础，不声称已验证可信原点、顺序索引、seek、音频priming或最终媒体边界。S01完成后继续S02/S03；Windows11/MSVC和固定Windows依赖运行证据仍缺，完整AT/PT状态未改变。

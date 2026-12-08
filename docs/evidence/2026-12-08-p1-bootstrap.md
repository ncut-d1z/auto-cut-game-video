# P1 首批代码与验证证据（2026-12-08）

## 1. 版本、授权及范围

- 用户指令：移动路线图/进度文档、冻结四份规范文档、开始代码实现。
- 文档冻结基线：DF-01-2026-12-08；冻结提交 [6996d352a5bc173a7bf704bdbc8865242772f7da](https://github.com/ncut-d1z/auto-cut-game-video/commit/6996d352a5bc173a7bf704bdbc8865242772f7da)。
- 实现版本：包含本文件、配套 JSON、源码及 PROGRESS v0.3 的同一提交；父提交为上述冻结提交。避免在提交内部伪造其自身 SHA。
- 对应任务：ROADMAP §3.2.1 的 P1-T01/T02/T03 工程子项；三个父任务尚未全部完成，P1 阶段门未通过。
- 当前交付：C++20 公共核心、工程诊断入口、单元测试、构建 presets、Win11 环境采集脚本、固定候选依赖清单及显式媒体库 smoke 入口。未实现 media reader、vision 服务、GUI、检测或导出。

结构化环境、执行结果和源码哈希见 [2026-12-08-p1-bootstrap.json](2026-12-08-p1-bootstrap.json)。`logs/` 下保存本轮精简命令日志；将临时绝对仓库路径统一替换为 `<repo>`、规范化末尾空行，不改变结果。构建产物和完整临时输出在忽略的 `build/`、`artifacts/` 中，不作为发布包。

## 2. 实际环境

| 项目 | 实际记录 |
|---|---|
| OS | Debian GNU/Linux 13 (trixie)，x86_64；Linux kernel 6.18.64 |
| C++ | GCC 14.2.0（Debian 14.2.0-19） |
| CMake | 4.5.1 |
| Ninja | 安装包 1.13.2；工具输出 `1.13.2.git.kitware.jobserver-pipe-1` |
| CPU/内存 | 识别到 AMD EPYC 9V74，当前可见 9 个逻辑 CPU；`MemTotal` 10,206,448 KiB。这些是宿主报告，未开展资源/性能验收 |
| Windows 11 / MSVC / SDK / PowerShell | 当前无可执行验证渠道；没有对应运行证据 |
| FFmpeg/OpenCV 开发库 | 未发现必需 pkg-config/头文件/CMake package；显式依赖配置因缺 OpenCV 失败 |
| GPU | 未检测或测试，N/A；本增量未实现加速 |
| Python | 3.12.16，仅用于可选独立数学参考核对及本轮证据整理；产品、CMake 默认构建和 CTest 不需要 Python |

CMake/Ninja 在本轮临时开发环境安装。该环境不代表用户的 Windows 配置，也不替代 AT-N01。

## 3. 实际命令与结果

| 检查 | 命令/配置 | 退出码及结果 |
|---|---|---|
| Debug 配置/构建 | `cmake --preset portable-dev-debug`；`cmake --build --preset portable-dev-debug` | 两条均 0 |
| Debug CTest | `ctest --preset portable-dev-debug --output-on-failure` | 0；2/2 通过、0 失败 |
| Release 配置/构建（修复后） | `cmake --preset portable-dev-release`；`cmake --build --preset portable-dev-release` | 两条均 0；保留 `-O3 -DNDEBUG` 与全部严格警告/`-Werror` |
| Release CTest | `ctest --preset portable-dev-release --output-on-failure` | 0；2/2 通过、0 失败 |
| core 直接运行 | 两个配置下 `acgv_core_tests` | 均 0；6/6 组，196,788 个运行期检查，0 失败 |
| 诊断启动 | Release `acgv_bootstrap --version`、`--self-check` | 均 0；版本 0.1.0；明确输出为补充宿主验证范围 |
| 非法参数 | Release `acgv_bootstrap --invalid` | 2，按预期拒绝 |
| preset 检查 | `cmake --list-presets=all` | 0；本宿主仅启用 portable 两套配置 |
| 默认平台门禁 | `cmake -S . -B build/platform-guard-final -G Ninja` | 1，按预期拒绝未显式允许的非 Windows 配置 |
| 缺媒体依赖 | `cmake --preset portable-dev-debug -B build/portable-dev-media-check -DACGV_BUILD_DEPENDENCY_SMOKE=ON` | 1，缺 OpenCV package；不能算媒体 smoke 通过 |
| 独立数学参考 | §5 的 C++ driver + Python Fraction | 0；72,000 项，0 差异 |
| AddressSanitizer / UndefinedBehaviorSanitizer | §6 的明确配置 | 构建/执行均 0；6/6 组；未验证泄漏检测 |

两个 CTest 条目为 `core.contracts` 和 `bootstrap.self_check`。Debug/Release 是同两项测试的两套配置，不能计成四种独立功能验收。196,788 是断言/运行期检查数，其中大部分为 int8 全输入对加、减、乘的穷举；不是 196,788 项业务验收。

## 4. 已覆盖的核心行为

1. 有符号/无符号加减乘边界、INT64_MIN、溢出拒绝；int8 全输入组合与较宽整数计算独立比较。
2. 正有理数时间基校验与约分、视频/音频时基等价、负预滚、重复 PTS、接近 int64 极值的时间顺序。
3. 五种显式舍入方式：向零、向下、向上、最近且中点远离零、精确；保留约 125 位中间乘积，最终不可表示时失败。公共核心不依赖 FFmpeg、浮点秒或 MSVC 不支持的 `__int128`。
4. 非空半开帧区间 `[start,end)`，正确包含起点、排除终点，拒绝空/逆序区间。
5. 不同类型的稳定 ID、源/流/时间轴 revision 一致性；零帧号/零 PTS 与缺失 optional 区分；不可靠 PTS 不能通过 FPS 补造。
6. `Result` 支持 move-only 值，取消返回独立错误；资源守卫移动后仅清理一次、正常解除及异常退出清理。

`FrameKey` 只保存并校验生产者声明的身份/时间质量，本增量尚未从真实媒体建立这些声明。统一媒体原点、VFR 解码、seek 与 EOF 边界仍属于 P1-T04/T05。

## 5. 独立有理数参考核对

生产实现使用四个 32 位分段进行宽整数运算；参考实现使用 Python `fractions.Fraction` 的任意精度整数，不复用生产算法。固定随机种子 `44135`，混合 int64 极值/特殊值和全范围随机 ticks，时间基为正 int32 范围。

- 12,000 次时间比较。
- 12,000 个换算输入 × 5 种舍入方式 = 60,000 次换算，包括不可精确表示和最终溢出时的错误。
- 总计 72,000 项，0 差异。输入和输出 SHA-256 见配套 JSON。

复现命令（本轮 Linux 开发环境实际执行；这不是 Windows 验收命令）：

```sh
mkdir -p artifacts/oracle
c++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Werror \
  -Iinclude tests/tools/time_oracle_driver.cpp \
  build/portable-dev-release/libacgv_core.a -pthread \
  -o artifacts/oracle/time_oracle_driver
python scripts/verify_time_math.py artifacts/oracle/time_oracle_driver
```

该工具是可选开发检查，未添加到默认 CTest，也不成为产品 Python 运行依赖。常规 CTest 已有固定独立 golden vectors。

## 6. 修复、失败及限制保留

**首次 Release 构建失败。** GCC 14 在 `-O3 -Werror` 下，对 int8 穷举测试中的 `std::array<Result<int8_t>,3>` 析构路径报 `maybe-uninitialized`。该数组显式初始化，未发现悬垂引用；将测试改为每次单独创建结果并调用 `checkInt8Result`，用 `get_if` 检查值，简化非平凡 variant 的生命周期。没有改动公共算术算法、关闭警告、减少检查或降低优化。修复后 Debug/Release 重测通过。

**Sanitizer 范围。** 早期运行因本环境的 ptrace 限制使 LeakSanitizer 报错退出 1。最终对提交源码重新构建并运行 ASan/UBSan，显式关闭 leak 检测；因此不能声称泄漏检查通过。最终实际命令：

```sh
g++ -std=c++20 -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined \
  -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Werror \
  -Iinclude src/core/time.cpp src/core/model.cpp tests/core/core_tests.cpp \
  -pthread -o artifacts/validation/acgv_core_sanitized
ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  artifacts/validation/acgv_core_sanitized
```

**媒体库未验证。** vcpkg registry 和 FFmpeg/OpenCV features 已固定并核对官方配方，CMake/测试代码已建立；本环境没有开发库，显式配置失败。没有降级为跳过后宣称成功，没有调用 ffmpeg.exe 实现业务。实际库构建、DLL 装载、媒体格式支持、许可证和分发条件仍未验证。

**Windows 未验证。** 环境脚本和 presets 已经源码审查；环境报告采用 `FileMode.CreateNew` 原子创建，防止覆盖既有证据。但未运行 PowerShell、MSVC 或 Windows 11；不能声称 AT-N01 或 P1 平台阶段门通过。下一步按 [BUILDING.md](../BUILDING.md) 在实际 Windows 11 环境采证，再完成固定依赖 smoke 和媒体层实现。

## 7. 验收口径

这些结果为 DD §3/4.2、AT-N05/N08 相关公共基础子项提供局部证据，不覆盖其完整业务条件。所有完整 AT/PT 状态仍按冻结需求矩阵，未自动改为 PASS；OP-01～OP-08 未自动关闭。没有性能优化结论、真实识别准确率、输出质量结论或发布就绪声明。

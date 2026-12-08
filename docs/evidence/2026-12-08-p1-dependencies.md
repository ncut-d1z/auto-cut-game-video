# P1 依赖链接与运行证据（2026-12-08）

## 1. 范围和版本

基于已同步提交 [9301003](https://github.com/ncut-d1z/auto-cut-game-video/commit/93010030b8d5c23f121af96e7662ca6a7deb7fad) 继续 P1-T02-S02。实现版本为包含本文件、依赖准备脚本、CMake 调整及 smoke 改进的同一提交；[机器记录](2026-12-08-p1-dependencies.json) 保存实际编译输入和日志 SHA256，不填尚不存在的自指提交号。四份 DF-01 文档与该基准逐字节相同。

实际宿主仍为 Debian GNU/Linux 13 x86_64、GCC 14.2.0、CMake 4.5.1、Ninja 1.13.2。已取得与现有运行库匹配的官方 Debian 开发包；18 包的版本、snapshot URL、大小和 SHA256 固定在 [包清单](../../scripts/debian13-host-packages.json)，由 [准备脚本](../../scripts/prepare_debian13_host_dependencies.py) 校验并解压到用户目录，不安装系统包。实际准备日志见 [prepare](logs/p1-dependencies-prepare.log)。具体复现方法及宿主依赖边界见 [DEPENDENCIES §5](../DEPENDENCIES.md#5-debian-13-宿主的补充开发依赖)。

| 实际链接库 | 头文件与运行库的版本 |
|---|---|
| libavformat | 61.7.103 |
| libavcodec | 61.19.101 |
| libavutil | 59.39.100 |
| libswscale | 8.3.100 |
| libswresample | 5.3.100 |
| OpenCV core/imgproc/imgcodecs | 4.10.0 |

FFmpeg 发行版本为 `7.1.5-0+deb13u1`。Smoke 逐库比较编译期和运行期版本，任一不同即失败。宿主的 FFmpeg/OpenCV 版本、构建 features 与 Windows vcpkg 候选不同；固定 Windows registry 未修改，未完成该 pin 的构建或 Windows 11 运行验证。实际 [FFmpeg configure / OpenCV build information](logs/p1-dependencies-build-information.log) 完整保留，不把宿主附带的 GPL、网络、GUI、其他算法模块作为本产品已选择的能力。

## 2. 实际执行

准备成功后设置 `PKG_CONFIG_PATH` 指向该前缀的 `lib/x86_64-linux-gnu/pkgconfig`，将同前缀的 `lib/x86_64-linux-gnu/cmake/opencv4` 传给 `OpenCV_DIR`。Debug/Release 分别使用 `build/dependency-host-debug` 和 `build/dependency-host-release`：

```sh
cmake -S . -B build/dependency-host-debug -G Ninja \
  -DACGV_PORTABLE_DEV=ON -DACGV_BUILD_DEPENDENCY_SMOKE=ON \
  -DACGV_WARNINGS_AS_ERRORS=ON -DBUILD_TESTING=ON \
  -DVCPKG_MANIFEST_MODE=OFF -DCMAKE_BUILD_TYPE=Debug \
  -DOpenCV_DIR="$ACGV_HOST_DEPENDENCY_PREFIX/lib/x86_64-linux-gnu/cmake/opencv4"
cmake --build build/dependency-host-debug --parallel 2
ctest --test-dir build/dependency-host-debug --output-on-failure --verbose
build/dependency-host-debug/acgv_dependency_smoke --build-information
```

Release 执行同组配置、构建及 CTest 命令，目录改为 `dependency-host-release`，类型改为 `Release`。两配置均未关闭警告或降低测试条件；上述所有步骤退出码为 0。FFmpeg 与 OpenCV 使用各自的 CMake interface target，后续 media 模块可只链接 FFmpeg。

| 配置 | CTest | 核心运行期检查 | 日志 |
|---|---|---|---|
| Debug | 3/3 PASS，0 失败/跳过 | 6/6 组，196,788 项，0 失败 | [configure](logs/p1-dependencies-debug-configure.log)、[build](logs/p1-dependencies-debug-build.log)、[CTest](logs/p1-dependencies-debug-ctest.log) |
| Release | 3/3 PASS，0 失败/跳过 | 6/6 组，196,788 项，0 失败 | [configure](logs/p1-dependencies-release-configure.log)、[build](logs/p1-dependencies-release-build.log)、[CTest](logs/p1-dependencies-release-ctest.log) |

三项 CTest 是 `core.contracts`、`bootstrap.self_check` 和 `dependencies.api_smoke`，两配置运行的是相同三项。依赖 smoke 实际验证五个 FFmpeg C API 库链接、资源分配/释放、精确时间换算/比较，以及单线程 CPU OpenCV 固定模板定位和 PNG 内存无损往返；没有启动 ffmpeg 外部程序。完整库构建信息仅由测试入口的显式参数打印；入库日志仅清理 OpenCV 输出的行尾空白，原始输出保留在 artifacts/validation/dependency-host/build-information.log。

## 3. 状态和限制

P1-T02-S02 的可用宿主链接/运行条件已满足；P1-T02 父任务及 P1-T02-S03 仍缺 Windows 11/MSVC/SDK、固定 Windows vcpkg 依赖和原生 Debug/Release 证据。此检查点尚不包含媒体 reader 的运行验收，P1-T04 正独立实现探测、顺序解码和合成夹具。没有把该 smoke 记为 MP4/MKV、VFR、B 帧、seek、GUI、导出或完整 AT/PT 通过；也不是产品分发包或性能评测。

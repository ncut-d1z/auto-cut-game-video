# 初始依赖与验证范围

本文件记录 P1-T02 的工程选择与可复现入口；任务状态见 [PROGRESS.md](PROGRESS.md)。冻结的需求与设计不因选择构建版本而变更。项目许可证与最终分发材料仍按需求 OP-07 处理。

## 1. 本轮可独立构建的 core

`acgv_core`、`acgv_core_tests` 和 `acgv_bootstrap` 只依赖 C++20 标准库。core 不包含 Win32、FFmpeg、OpenCV 或 GUI 头文件。工程使用 CMake presets 与 CTest；测试程序用显式运行期检查，不依靠 Release 中会被关闭的 `assert`。当前 `acgv_bootstrap` 是工程启动诊断，未实现最终桌面工作流。

非 Windows 主机必须显式选择 `portable-dev-*` 或设置 `ACGV_PORTABLE_DEV=ON`；该路径只产生局部开发证据，不能替代 Windows 11 运行验收。完整构建步骤见 [BUILDING.md](BUILDING.md)。

## 2. FFmpeg / OpenCV 候选清单

`vcpkg.json` 固定官方 registry 提交：

`a06f181f28277b10436c3d239af078d6d0c1bc32`（2026-12-08 检查）。

| 依赖 | 该基线中的版本 | 本工程显式选择的 features | 用途 |
|---|---|---|---|
| ffmpeg | 9.1，port-version 3 | avcodec、avformat、swresample、swscale；default-features=false | 五个 C API 库及时间值/分配 smoke，avutil 为基础组件 |
| opencv4 | 4.14.0 | png；default-features=false | core/imgproc/imgcodecs，CPU 模板匹配及无损 PNG 内存往返 smoke |

清单通过项目 feature `media-smoke` 显式启用；默认 core preset 关闭 vcpkg manifest 安装，不隐式下载全部媒体依赖。`win11-x64-media-debug/release` 使用 `x64-windows` triplet，启用此 feature 和 `ACGV_BUILD_DEPENDENCY_SMOKE`。请将 vcpkg checkout 固定到上述提交，再 bootstrap；不要在本轮证据中以更新后的 registry 替代该基线。

初始清单不选择 FFmpeg 的 ffmpeg/ffprobe/ffplay 可执行程序、network、gpl、nonfree 或硬件加速 features；OpenCV 不选择 dnn、CUDA、OpenCL、Python、OCR、videoio 后端或自身 GUI features。它只定义当前 smoke 的构建范围，不代表已选定完整导出编码器、法律许可结论或已通过 CPU 完整工作流。构建工具的脚本依赖不构成产品 Python 运行依赖。

锁定 registry 决定配方及依赖解析起点；真正可复现的 Windows 证据还需保存 vcpkg 实际解析清单、下载哈希、triplet、工具链/SDK、FFmpeg configure 文本、OpenCV build information、Debug/Release 链接及运行结果。未完成这些记录前不把 P1-T02 或 AT-N02 标为通过。不同环境的系统依赖不能冒充这个 vcpkg 基线的构建结果。

## 3. Smoke 的边界

`tests/integration/dependency_smoke.cpp` 在同一 C++ 进程直接链接五个 FFmpeg C API 库，检查资源分配与精确时间基换算；使用 CPU OpenCV 在固定合成矩阵上定位模板，并完成 PNG 无损内存往返。它不读用户录像、不调用外部程序、无媒体网络访问，且没有实现 media/vision 服务。

该 smoke 的运行状态和实际依赖版本以 [PROGRESS.md](PROGRESS.md) 及证据为准。它不能证明 MP4/MKV、VFR、B 帧、Unicode 输入路径、解码循环、seek、精确导出或 Windows 11 GUI 已通过；这些仍属于后续 P1/P2/P4/P5 任务。

## 4. 可核查的官方来源

- [固定 vcpkg 提交](https://github.com/microsoft/vcpkg/commit/a06f181f28277b10436c3d239af078d6d0c1bc32)
- [FFmpeg port 清单](https://github.com/microsoft/vcpkg/blob/a06f181f28277b10436c3d239af078d6d0c1bc32/ports/ffmpeg/vcpkg.json)
- [OpenCV port 清单](https://github.com/microsoft/vcpkg/blob/a06f181f28277b10436c3d239af078d6d0c1bc32/ports/opencv4/vcpkg.json)
- [Microsoft vcpkg 版本规则](https://learn.microsoft.com/en-us/vcpkg/users/versioning)
- [OpenCV 模板匹配 API](https://docs.opencv.org/4.x/df/dfb/group__imgproc__object.html)
- [FFmpeg 库 API](https://ffmpeg.org/doxygen/trunk/index.html)

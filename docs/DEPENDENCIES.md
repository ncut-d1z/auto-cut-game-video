# 初始依赖与验证范围

本文件记录 P1-T02 及 P2-T01 的工程选择与可复现入口；任务状态见 [PROGRESS.md](PROGRESS.md)。冻结的需求与设计不因选择构建版本而变更。项目许可证与最终分发材料仍按需求 OP-07 处理。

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

## 5. Debian 13 补充开发环境（2026-12-08）

为了在当前主机实际编译和运行媒体 C API 检查，新增一套与 Windows 清单分开的宿主开发依赖准备方式。当前主机已有 Debian FFmpeg `7:7.1.5-0+deb13u1` 和 OpenCV `4.10.0+dfsg-5` 运行库，但没有开发头文件和 CMake/pkg-config 元数据。脚本从固定 Debian snapshot 获取对应包，校验已登记 SHA256，再解压到用户目录；它不执行系统安装、不修改 `/usr`，也不更换 Windows vcpkg 基线。

| 宿主组件 | 实际库/API 版本 |
|---|---|
| libavformat | 61.7.103 |
| libavcodec | 61.19.101 |
| libavutil | 59.39.100 |
| libswscale | 8.3.100 |
| libswresample | 5.3.100 |
| OpenCV core / imgproc / imgcodecs | 4.10.0 |

固定包清单为 [scripts/debian13-host-packages.json](../scripts/debian13-host-packages.json)，包含 18 个 Debian `amd64` 包的精确版本、snapshot URL、长度和 SHA256。来源是 `20261204T015000Z` 的 Debian trixie 与 trixie-security 包索引。清单包括五个 FFmpeg 开发包、四个 OpenCV 开发包、三个直接使用的 OpenCV 运行库，以及当前宿主缺失但官方 OpenCV CMake 全模块导出要求存在的六个运行库。其他未参与本项目链接的 OpenCV 导出路径引用现有同版本宿主文件，保持官方 CMake 配置不变。项目仍只链接 `core/imgproc/imgcodecs`，不因此增加识别算法或 GUI 后端。

准备脚本只适用于具备上述运行库的 Debian 13 amd64 宿主，需要 Python ≥ 3.11 和 `dpkg-deb`；Python 用于开发环境准备，不是应用运行依赖。它在解压前调用五个 FFmpeg 库的版本 API 校验宿主与头文件版本，并拒绝缓存包的 SHA256 不一致。缓存、头文件、库、配置和原始证据都放在 Git 忽略的 `artifacts/host-dependencies/`；`--destination` 可指定其他用户可写位置。

```sh
python scripts/prepare_debian13_host_dependencies.py
. artifacts/host-dependencies/environment.sh

cmake -S . -B build/dependency-host-debug -G Ninja \
  -DACGV_PORTABLE_DEV=ON -DACGV_BUILD_DEPENDENCY_SMOKE=ON \
  -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Debug \
  -DOpenCV_DIR="$ACGV_HOST_DEPENDENCY_PREFIX/lib/x86_64-linux-gnu/cmake/opencv4"
cmake --build build/dependency-host-debug --parallel 2
ctest --test-dir build/dependency-host-debug --output-on-failure
```

Release 使用独立目录并将 `CMAKE_BUILD_TYPE` 改为 `Release`。准备脚本生成 `prepared.json`（包清单哈希、实际宿主 FFmpeg 库哈希/API 版本、前缀和 OpenCV 配置位置）以及显式加载的 `environment.sh`。FFmpeg 动态库使用已经核对版本的宿主运行库；OpenCV 三个直接依赖来自解压包，其他间接运行依赖仍来自宿主。此目录不是独立可分发包，也不意味着构建可脱离该宿主复现。

已实际执行的依赖 smoke、Debug/Release 及编译/运行版本核对，见 [P1 依赖证据](evidence/2026-12-08-p1-dependencies.md)；任务状态仍由 PROGRESS 维护。宿主的 FFmpeg 构建选项与 Windows 候选清单不同，包括宿主已经启用的 GPL/外部库选项；不能将这些结果作为 Windows vcpkg pin、Windows 11 实机、目标编码器选择或分发许可的验证。


## 6. GameProfile JSON 与 PNG 预检（2026-12-09）

`ACGV_BUILD_PROFILES=ON` 增加 `acgv::profile`，并要求 `ACGV_BUILD_MEDIA=ON`。`profiles` vcpkg feature显式选择nlohmann-json、zlib及既有FFmpeg/OpenCV的必要features；registry baseline保持本文件§2原值。四个media presets同时开启profile，core-only presets仍不引入这些依赖。OpenCV查找由profile或smoke任一需求触发，关闭smoke仍可运行profile测试。

固定baseline中的nlohmann-json版本为3.12.0、port-version 2、MIT；Windows使用 `find_package(nlohmann_json 3.12.0 EXACT CONFIG REQUIRED)`。宿主准备脚本从官方v3.12.0单头文件和许可证建立独立缓存，不将第三方大文件加入仓库。两个输入必须符合以下固定内容：

| 文件 | 字节数 | SHA-256 |
|---|---:|---|
| single_include/nlohmann/json.hpp | 953436 | aaf127c04cb31c406e5b04a63f1ae89369fccde6d8fa7cdda1ed4f32dfc5de63 |
| LICENSE.MIT | 1076 | 46a65cffd1ea955132d95a8dd921640714a8d6b537d2e4e482d31145ae95b603 |

```sh
python3 scripts/prepare_profile_json_dependency.py
```

默认输出 `artifacts/host-dependencies/nlohmann-json-3.12.0/`，支持 `--output-dir`。已具有官方文件时，可同时提供 `--header-file /path/json.hpp --license-file /path/LICENSE.MIT` 离线准备；两者必须成对、仍核验固定size/hash。所有目标先检查，既有不同字节拒绝覆盖。`prepared.json`记录版本、来源及hash；CMake再次核验头文件版本宏和SHA，并通过 `ACGV_JSON_INCLUDE_DIR` 以SYSTEM include传播。Python仅用于开发准备，不是应用运行依赖。

zlib用于流式核验PNG IDAT解压长度及结束状态，固定scratch后再调用OpenCV解码；CMake显式链接 `ZLIB::ZLIB`。当前宿主已安装zlib1.3.1，实际头/运行库及哈希随本轮证据记录；它与OpenCV/libpng版本同样不能替代Windows固定vcpkg实际构建证据。此预检只接受[PROFILE_SCHEMA](PROFILE_SCHEMA.md)列出的PNG语义，不把第三方库的广泛解码能力等同于本工程已验证范围。

官方来源：[nlohmann v3.12.0 release](https://github.com/nlohmann/json/releases/tag/v3.12.0)、[固定vcpkg port](https://github.com/microsoft/vcpkg/blob/a06f181f28277b10436c3d239af078d6d0c1bc32/ports/nlohmann-json/vcpkg.json)、[SAX API](https://json.nlohmann.me/api/basic_json/sax_parse/)、[数字行为](https://json.nlohmann.me/features/types/number_handling/)、[zlib manual](https://zlib.net/manual.html)。

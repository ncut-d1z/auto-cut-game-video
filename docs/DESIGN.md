# 概要设计

- 项目名称：auto-cut-game-video
- 文档版本：v0.5
- 修订日期：2026-12-08
- 需求依据：[需求分析 v0.5](REQUIREMENTS.md)（冻结基线 DF-01-2026-12-08）
- 状态：FROZEN；2026-12-08（Asia/Singapore）用户确认的基线 DF-01-2026-12-08；冻结不代表实现或验收通过
- 范围：Windows 本地录像的模板匹配、时序分析、交互式复核及自动视频切割
- 需求覆盖与验收状态：[需求分析](REQUIREMENTS.md) §12「需求追踪与自测」
- 配套：[详细设计 v0.4](DETAILED_DESIGN.md)、[分辨率兼容与性能专项测试方案 v0.3](PERFORMANCE_TEST_PLAN.md)、[代码实现路线图](ROADMAP.md)、[项目开发进度](PROGRESS.md)

### 修订历史

| 版本 | 日期 | 变更摘要 |
|---|---|---|
| v0.1 | 2026-12-05 | 基于 DEC-01～DEC-12 建立 OpenCV 模板匹配方案的概要设计 |
| v0.2 | 2026-12-06 | 根据单人项目复评补接口契约、粗检测阈值 schema、流策略、配置迁移、术语映射、部署许可、测试及风险闭环；复评后澄清 InvalidCandidate 与正常未命中的区别，统一半开帧区间示例及普通章节引用；不改变已确认 DEC |
| v0.3 | 2026-12-07 | 落实 DEC-13/14 和 NFR-11～17：分辨率解耦、任意画幅适配、BALANCED 默认策略、资源预算与独立硬件后端、专项测试及支持矩阵；保留原有约束；复评补充专项编号与 ROI 互斥契约引用；补 schema 总表导航、任务终态及 GPU 设备选择契约 |
| v0.4 | 2026-12-08 | 落实 DEC-15/NFR-01 的 Windows 11 强制运行与验收约束；明确平台/工具链待验证项、阶段门及发布验证；任务分解与状态由 ROADMAP/PROGRESS 维护 |
| v0.5 | 2026-12-08 | 按用户明确指令冻结为 DF-01-2026-12-08；更新配套路径与实现授权状态，保留待验证设计输入、业务开放项和验收门禁 |

## 1. 设计原则与技术选型

采用 C++ 原生桌面架构，严格维持 FFmpeg 视频处理、OpenCV 图像模板匹配、时序推理、GUI、工程持久化相互解耦。

| 技术 | 职责 | 状态 |
|---|---|---|
| C++20 | 核心逻辑、RAII、并发、类型安全 | 建议基线 |
| Win32 API / Common Controls | 原生窗口、消息、文件对话框、控件 | 确定 |
| Direct2D / DirectWrite（可选 Direct3D 11） | 画面、标注和时间轴渲染；预览加速 | 建议 |
| OpenCV core / imgproc / imgcodecs | 模板图像、ROI、预处理、模板匹配 | 确定 |
| FFmpeg libavformat / libavcodec / libavutil / libswscale / libswresample | 解封装、解码、编码、时间戳、像素转换、音频重采样、封装 | 确定，直接 C API |
| CMake / MSVC / vcpkg | 构建、Windows x64 工具链、依赖管理 | 建议 |
| JSON（例如 nlohmann/json） | 带版本的游戏配置、工程和结果 | 建议 |
| OpenCV CUDA（可选） | 在设备和构建支持时加速模板匹配 | 待验证 |
| FFmpeg 硬件设备上下文及硬件编码器（可选） | 视频解码和编码加速 | 待验证 |

DEC-15 确定 Windows 11 客户端为必需运行与验收平台；首选 x64 原生构建作为工程基线候选，实际 Windows 11 发行版/构建号与架构支持由 OP-06 验证，其他平台不属于本轮强制范围。DEC-13/14 确定广泛分辨率兼容与默认 BALANCED；正确性、用户选定的输出质量、资源预算是筛选条件，不以任何单项性能为最高目标。不引入 YOLO、ONNX Runtime、PyTorch 或 Python 运行时。不通过 shell 或 ffmpeg.exe 执行应用的核心视频处理。GPU 为独立可选能力，CPU 基线始终保留。依赖版本由正式开发阶段锁定，许可证及分发要求按 §17 审查。

### 1.1 设计决策锁定条件

确定项来自 DEC，除非用户改变需求，否则不得由实现自行更换。下表为冻结基线中明确保留的待验证设计输入及门禁；文档冻结不将这些候选值自动转为已验证结论，它们不是新增 DEC。

| 设计输入 | 当前建议 / 可选方案 | 锁定条件与阶段 |
|---|---|---|
| C++20、MSVC、CMake/vcpkg、Windows 11 x64 | Windows 11 运行是强制需求（DEC-15），其 x64 架构与工具链为建议基线；依赖获取可比较固定工具链与其他可复现方式 | P1：真实 Windows 11 客户端 CPU 构建/运行 smoke、媒体解码、Unicode 路径测试；记录 OS/构建号/架构、工具链版本及支持范围（OP-06/07） |
| Direct2D/DirectWrite、Direct3D 11 | Win32 原生 UI 确定；渲染后端为建议 | P5：高 DPI、ROI 坐标、预览流畅性及设备兼容验证 |
| JSON 序列化库及 schema | 候选 nlohmann/json；schema v1 为逻辑草案 | P2/P6：配置校验、版本迁移、往返及损坏数据测试（AT-F04/F11/F26） |
| TM_CCOEFF_NORMED 等方法、阈值及尺度 | CPU 基线；每模板调参 | P2：合成匹配正确性；真实默认值待 OP-01/02 关闭 |
| 事件时序及剪辑边界 | 可配置 FIRST_HIT/LAST_HIT、偏移、半开区间 | P3：合成事件用例；具体游戏默认值待 OP-03 |
| 快速/精确导出实现与默认编码组合 | Stream copy 与完整重新编码确定；MP4/H.264/AAC 为候选 | P4：时间轴、关键帧、音视频同步、流兼容及输出验证（OP-04/05） |
| GPU | OpenCV CUDA 和 FFmpeg 硬件后端为候选，CPU 必须完整 | P7：设备与方法兼容、数值一致性、整体耗时；未达到收益可不启用（OP-06/08） |
| 发布包及许可证 | 不预设静态/动态链接、分发许可 | P8：按 §17 及 OP-07 核对实际构建和材料 |

## 2. 系统总体架构

```mermaid
flowchart TD
    U["Win32 GUI"] --> A["应用服务与任务调度"]
    U --> P["预览及 ROI 编辑"]
    A --> G["游戏配置 / 工程存储"]
    P --> V["FFmpeg 媒体访问"]
    A --> V
    V --> F["显示帧 / PTS / 时间基"]
    G --> M["OpenCV 模板匹配"]
    F --> M
    M --> T["命中归并 / 事件确认"]
    T --> S["对局配对与异常检查"]
    S --> R["剪辑区间 / 人工修正"]
    R --> U
    R --> E["FFmpeg 导出服务"]
    V --> E
    E --> O["每局独立视频及导出报告"]
    T --> G
    R --> G
```

核心数据链：MediaSource → DecodedFrame → FrameDetection → PatternInterval → GameEvent → MatchInterval → ClipRequest → ExportResult。

GUI 仅通过应用服务访问业务功能，不直接操作 FFmpeg 句柄、OpenCV 工作线程或内部队列。分析结果与人工编辑区分存储，重新分析不能默默覆盖已有人工修正。

## 3. 模块职责及边界

| 模块 | 职责 | 主要输入/输出 |
|---|---|---|
| app | 应用生命周期、命令、任务状态、配置与服务编排 | GUI 命令 / 任务进度 |
| ui | Win32 GUI、预览、ROI、时间轴、结果列表 | 应用模型 / 用户编辑命令 |
| media | FFmpeg RAII、探测、解码、流索引、时间轴、seek | 文件 / 媒体信息与显示帧 |
| profile | 模板资源、配置校验、版本迁移 | 配置及图片 / 不可变快照 |
| vision | 图像预处理、模板适配、多尺度匹配、得分计算 | 显示帧及模板 / 检测记录 |
| analysis | 逐帧/抽样扫描、候选窗口、精检测、结果排序 | 视频+配置 / 原始检测记录 |
| temporal | 连续区间、去抖、事件确认、配对、异常分类 | 有序检测记录 / 对局候选 |
| editing | 时间轴区间编辑、撤销重做、导出资格判定 | 对局候选+编辑操作 / 剪辑请求 |
| export | 快速流复制、精确编码、输出验证 | ClipRequest / ExportResult |
| storage | JSON 工程、模板资产、缓存、日志、交换格式 | 持久化数据 / 恢复结果 |
| diagnostics | 结构化日志、计时、评估及测试辅助 | 运行记录 / 报告 |

业务层不依赖 Win32；图像与媒体层对外暴露自有数据类型或只读视图，不让 GUI 负责 AVFrame 或 AVPacket 释放。导出模块不依赖视觉算法。

### 3.1 候选目录结构

```text
auto-cut-game-video/
├── README.md
├── docs/
│   ├── REQUIREMENTS.md
│   └── DESIGN.md
├── CMakeLists.txt
├── CMakePresets.json
├── vcpkg.json
├── include/acgv/
├── src/
│   ├── app/
│   ├── ui/
│   ├── media/
│   ├── profile/
│   ├── vision/
│   ├── analysis/
│   ├── temporal/
│   ├── editing/
│   ├── export/
│   ├── storage/
│   └── diagnostics/
├── resources/
├── tests/
│   ├── unit/
│   ├── integration/
│   └── fixtures/
└── scripts/
```

除本轮 Markdown 文档外，其余目录和文件仅为规划，尚不存在，也不要求在需求阶段创建空占位。

## 4. 媒体时间轴与帧访问

### 4.1 时间模型

采用 FFmpeg 媒体时间轴作为权威时间源。对视频显示帧记录：

- sourceId、streamIndex、从零开始的 displayIndex（完整顺序解码或可靠索引确定）。
- 原始 PTS（如有）、best effort timestamp（如有）、时间基分子分母、时间戳来源及可靠性。
- 统一媒体时间轴上的相对时间、帧持续时间或下一帧边界（如可确定）。
- 显示分辨率、像素格式、旋转/显示矩阵等必要信息。

时间戳换算定义为：给定时间基 num/den，时间秒数为 timestamp × num / den。内部使用整数时间戳与有理数时间基，必要时使用 av_rescale_q 等安全换算；秒数浮点仅用于显示和非权威统计。应用统一定义媒体时间原点，并记录各流相对该原点的偏移，禁止把视频、音频分别无条件归零而破坏同步。

视频有 B 帧时不能用包序号或 DTS 代替显示顺序。VFR 不使用帧号除 FPS 推算时间。对时间戳缺失、重复、非单调、间断等情况保留原始信息与异常状态；无法确认时不承诺帧精确切割。

### 4.2 解码及定位

- 通过 avformat_open_input、avformat_find_stream_info 读取流信息，以 avcodec_send_packet / avcodec_receive_frame 驱动解码。
- 用 RAII 封装 AVFormatContext、AVCodecContext、AVFrame、AVPacket、SwsContext、SwrContext 等，按所有权及时释放资源；正确处理 EAGAIN、EOF 及解码器 flush。
- 独立解码会话用于预览、分析、局部精检测和导出；禁止在多个线程并发访问同一可变 FFmpeg 上下文。
- 定位通过 avformat_seek_file 或适当的 seek API 从目标之前的可解码位置开始，刷新解码器并向前解码至目标显示帧；不能假定 seek 直接返回目标帧。
- 建立可选时间/关键帧/显示帧索引；只在有可靠索引或从已知帧连续解码时赋予全局 displayIndex，避免局部扫描重置帧号。PTS 重复时结合显示顺序等身份信息。
- 解码器输出经统一显示方向、像素和色彩转换得到原生显示栅格；匹配可再按 §5.3 转为独立分析栅格，预览和模板采集均映射回原生显示坐标。支持可变尺寸或格式变化时应重新校验配置并记录。
- 分析可以只解码选定视频流；播放/导出对所选音轨另行处理。

## 5. 游戏配置、模板与 ROI

### 5.1 坐标约定

参考帧使用统一方向的原始显示像素坐标，原点为左上角。模板 ROI 是参考帧内的像素矩形，生成的模板保存为无损 PNG。GUI 进行等比例缩放、留黑边、DPI 变换或滚动时，必须逆变换到参考帧坐标后才可截图。

搜索 ROI 则在目标视频的统一显示坐标内定义；默认全帧，可用归一化矩形 (x,y,w,h) 适配不同分辨率，限制为有效图像范围。不得把模板 ROI 自动等同于搜索 ROI。若 UI 位置固定，用户可设置更小搜索区域以提高效率并降低误检。

多分辨率适配策略：固定参考尺度、基于参考尺寸的比例适配或在用户给定有限尺度集合内搜索。宽高比、黑边、HUD 缩放或画面裁切变化时必须显式处理或采用不同 profile，不保证仅归一化即可正确适配。

### 5.2 配置结构（建议 schema v1）

以下为示意值，不是已校准的检测阈值或时序参数。

```json
{
  "schemaVersion": 1,
  "profileId": "example-game",
  "name": "示例游戏",
  "referenceSize": {"width": 1920, "height": 1080},
  "templates": [
    {
      "id": "start-01",
      "name": "开局标识",
      "eventType": "START",
      "enabled": true,
      "image": "templates/start-01.png",
      "sourceRoiPx": [710, 390, 500, 140],
      "searchRoiNormalized": [0.2, 0.2, 0.6, 0.5],
      "method": "TM_CCOEFF_NORMED",
      "preprocess": "GRAYSCALE",
      "threshold": 0.90,
      "coarseThreshold": 0.85,
      "scaleMode": "REFERENCE_SIZE",
      "scales": [1.0]
    },
    {
      "id": "end-01",
      "name": "结局标识",
      "eventType": "END",
      "enabled": true,
      "image": "templates/end-01.png",
      "sourceRoiPx": [680, 160, 560, 160],
      "searchRoiNormalized": [0.1, 0.0, 0.8, 0.6],
      "method": "TM_CCOEFF_NORMED",
      "preprocess": "GRAYSCALE",
      "threshold": 0.90,
      "coarseThreshold": null,
      "scaleMode": "REFERENCE_SIZE",
      "scales": [1.0]
    }
  ],
  "analysis": {
    "mode": "DENSE",
    "coarseHz": 5,
    "refineMarginMs": 1500,
    "spatial": {
      "dense": {"mode": "NATIVE", "maxWidth": null, "maxHeight": null},
      "coarse": {"mode": "NATIVE", "maxWidth": null, "maxHeight": null},
      "refine": {"mode": "NATIVE", "maxWidth": null, "maxHeight": null}
    }
  },
  "temporal": {
    "minHits": 2,
    "minDurationMs": 0,
    "maxGapMs": 200,
    "minMatchDurationMs": null,
    "maxMatchDurationMs": null
  },
  "boundaries": {
    "startAnchor": "FIRST_HIT",
    "endAnchor": "FIRST_HIT",
    "startOffsetMs": 0,
    "endOffsetMs": 0,
    "preRollMs": 0,
    "postRollMs": 0
  }
}
```

实际实现补充模板哈希、参考帧来源（媒体身份、流、帧标识、时间基）、模板自身参考尺寸、配置 revision 及算法参数。工程保存时使用相对资产路径并验证其位于允许目录内；分析任务开始时冻结不可变配置快照，避免 GUI 中途更改导致同一任务使用不同参数。

配置字段及校验契约（schema v1 仍是未实现设计草案）：

| 字段 | 语义及校验 |
|---|---|
| schemaVersion / profileId / revision | schemaVersion 为整数；profileId 非空；revision 标识不可变快照 |
| templates[].id / eventType | ID 在 profile 内唯一；类型仅 START 或 END；至少有一个启用的有效 START 和一个 END 才可启动自动完整对局分析 |
| sourceRoiPx / searchRoiNormalized | 前者整数像素矩形，宽高为正且不超参考帧；后者给出时各坐标有限、宽高为正、边界在 [0,1] 内；仅当 searchRoiNormalized 与 searchAnchor 均空/缺省时全源显示栅格搜索，互斥校验见 §5.3、详细设计 §5.3.2 |
| activeRegionNormalized / templates[].searchAnchor / referenceActiveSize / scaleBasis | 均属于当前未发布 schema v1 的可选扩展；仅在明确配置时生效；字段值域、缺省、互斥及参考尺度基准按 §5.3 和详细设计 §5.3.2 校验，不另设隐式优先级 |
| method / threshold | 匹配方法必须受当前 CPU 实现支持；TM_CCOEFF_NORMED 阈值范围 [-1,1]，TM_CCORR_NORMED 与 TM_SQDIFF_NORMED 为 [0,1]（本设计使用非负 8 位图像）；有限值且方向正确 |
| coarseThreshold | 每模板独立的可选有限数值；null 或缺省表示复用 threshold。相关类粗阈值须 ≤ 精阈值，SQDIFF 类须 ≥ 精阈值，且在该方法合法值域内；仅 COARSE_TO_FINE 粗检测使用 |
| scaleMode / scales | 合法尺度策略；尺度有限且 >0；固定或参考尺寸适配时使用对应基准尺度，多尺度集合须有限、去重并受资源限制 |
| analysis.mode / coarseHz / refineMarginMs | mode 仅 DENSE 或 COARSE_TO_FINE；后者 coarseHz 有限且 >0，精检测扩张量为非负整数毫秒；DENSE 忽略粗检测专用字段 |
| analysis.spatial.{dense,coarse,refine} | 各阶段 NATIVE（缺省，上限为空）或 MAX_FIT（至少一个正整数尺寸上限，不放大、保持比例）；独立校验，实际尺寸及映射按 §5.3、详细设计 §5.3.3；不能因运行模式隐式启用降采样 |
| temporal / boundaries | minHits 为正整数；间隙、持续时间及 pre/post 非负；最短不超过最长；偏移量可带符号；anchor 仅允许已支持枚举 |
| assetHash / image / reference metadata | 资源存在、哈希一致、路径安全、来源可追踪；模板/目标预处理后的类型与尺寸合法 |

参数错误在任务启动前返回 InvalidConfig 及字段路径，不静默修正。示例 0.90/0.85 仅用于表达 schema 语义；实测阈值待 OP-02。空间配置与可选锚定字段见 §5.3，运行资源配置独立于 profile，见 §12.1。

### 5.3 分辨率、画幅及空间分析适配（DEC-13、NFR-11/13）

| 层 | 坐标与职责 |
|---|---|
| 源编码栅格 | FFmpeg 解码的实际宽、高、像素格式及时间戳；不依据显示器尺寸推算 |
| 源显示栅格 | 统一显示方向后的参考像素栅格；必要显示变换及 SAR 单独记录；原始截图、模板来源及最终匹配框使用该坐标 |
| 有效画面区域 | 默认全源显示栅格；用户明确设置的黑边/窗口裁片矩形，可按 profile/变体保存 |
| 分析栅格 | 仅视觉识别用途；可原生或按上限等比缩小，保留与源显示栅格的双向变换、实际整数尺寸及 formatEpoch |
| 预览/GUI | 显示器工作区、DPI、内容留边与 SAR 映射独立；不得作为模板像素或分析分辨率 |
| 输出 | 快速复制沿用源编码数据；精确导出从原始解码视频取得画面，默认保持源显示分辨率、方向/比例及用户质量设置；非兼容组合拒绝或经用户确认转换 |

输入不使用固定分辨率白名单；正尺寸、合法格式、受检的像素/stride/缓冲容量、FFmpeg 解码/编码能力、模板适用条件和资源预算共同决定是否可处理。源格式变化产生 formatEpoch，校验并重建分析映射与模板缓存；无法支持的变更明确记录覆盖或拒绝导出。源可解码不等于任意模板或编码组合可用，分别报告。

同宽高比可参考缩放，FIXED 适合固定像素 UI；MULTI_SCALE 用有限候选尺度。对于不同宽高比或黑边，不自动非等比拉伸模板；可通过固定像素/显式等比基准、多模板、不同画幅变体、有效画面区域及锚定 ROI 适配。锚定 ROI 由用户在 GUI 编辑，支持左/右/上/下/中心相对位置与偏移，未配置则仍使用既有 searchRoiNormalized。未发布的 schema v1 可选扩展包含 activeRegionNormalized、templates[].searchAnchor、referenceActiveSize 和 scaleBasis，完整字段及校验见详细设计 §5.3.2。非空 searchAnchor 与非空 searchRoiNormalized 互斥，二者均空/缺省才使用全源显示栅格搜索；仅设有效区域不会自动缩小搜索范围。旧字段行为不变。

analysis.spatial.{dense,coarse,refine} 独立控制空间尺寸；每项 mode=NATIVE 或 MAX_FIT，MAX_FIT 的 maxWidth/maxHeight 至少一个正整数，保持长宽比，不放大源图；NATIVE 时上限应为空。缺省均 NATIVE；未配置降采样不得由 BALANCED 自动启用。空间与时间检测策略分离，降采样后仍使用原始 FrameKey/PTS。对低分辨率模板不可辨、候选尺度/ROI 不合法或未验证精度时，提示使用原生分析或其他 profile，不能静默改变阈值、范围或样本。DENSE 仅用 dense 空间设置与 threshold；COARSE_TO_FINE 分别使用 coarse/refine 空间设置，粗阶段使用 coarseThreshold（缺省复用 threshold）、精阶段使用 threshold。实际适配尺寸、映射、插值、阈值与缓存键写入分析记录。可建议经过独立样本验证的粗阶段缩小方案，仍须符合用户选择的精度约束；精阶段保留独立原生选项。

详细坐标、舍入、变体及缓存规则见详细设计 §5.3、§6.4。输出质量与检测性能分别验证（专项方案）。

## 6. OpenCV 模板匹配设计

### 6.1 算法

对每个启用模板 T、候选帧图像 I 及其搜索区域 R：

1. 对模板和目标搜索图像应用一致的色彩转换、灰度化等预处理；默认灰度，必要时保持 BGR 以区分颜色不同的标识。
2. 按配置计算模板的目标尺度，对每个合法候选尺度缩放模板；预计算并缓存模板图像。
3. 校验模板非空、类型与通道一致、尺寸不超过搜索 ROI、方差满足方法要求。
4. 调用 cv::matchTemplate(searchImage, scaledTemplate, response, method) 计算响应图。
5. 用 cv::minMaxLoc 提取最优位置和分数；相关类取最大有效响应，SQDIFF 类取最小有效响应。对退化或非有限候选响应先标为无效，不能仅在选中虚假最大值后宣称整帧不命中。仅当输入配置与搜索区域合法，但所有被评估的候选响应均退化或非法、无法取得有效得分时，返回 InvalidCandidate；非法配置、ROI 越界等前置条件错误按 §10.2 单独处理。将位置从搜索 ROI 坐标变换回完整目标帧。
6. 存在有效候选时，根据方法与模板独立阈值判断命中：相关类最佳得分 ≥ 阈值、SQDIFF 类最佳得分 ≤ 阈值为命中；反之为正常未命中（非错误，绝不是 InvalidCandidate）。两种正常结果均保留有效最佳得分、尺度和匹配框；无效或失败结果记录对应原因，不伪造得分和匹配框。若需要诊断多个峰值，可在响应图上提取局部极值并去重，但首版事件识别只需每模板最优候选。

基线使用 TM_CCOEFF_NORMED，即对模板和对应图像块去均值后的归一化相关：

    r(x,y) = sum(T' * I') / sqrt(sum(T'^2) * sum(I'^2))

其中 T' 和 I' 分别是模板与候选图像块的去均值结果，r 越大越相似。模板与候选块的方差退化时，归一化相关没有可靠判别意义，必须通过低纹理检查及有限性检查拒绝退化分数；不得把库返回的异常高分直接当成命中。

备选仍属于 OpenCV 模板匹配的 TM_CCORR_NORMED、TM_SQDIFF_NORMED；对于 SQDIFF 类使用 score ≤ threshold 为命中，相关类使用 score ≥ threshold；粗检测以 §5.2 的有效粗阈值代替 threshold。不同方法的得分、不同模板的分数不能直接视为同一概率尺度。首版不实现 mask，后续若实现则需验证所用 OpenCV 版本、匹配方法及 GPU 后端的 mask 支持情况。

### 6.2 多模板、多尺度与匹配质量

- 每个模板独立阈值、搜索区域、预处理和尺度；同类任一有效命中可贡献事件证据，不按最大分数删除其他证据。
- 首版基线不强制实现旋转不变、透视不变匹配；可通过用户额外模板、受控多尺度和 profile 解决已知变化。
- 开始/结束同时命中产生冲突；保留双方证据供 temporal 模块和用户处理。
- 提供试匹配界面：展示模板图、目标框、匹配方法、分数、阈值、命中状态，支持在正样本和负样本上调参。
- 识别仅采用模板匹配；灰度化、尺度变换、图像方差检查等属于预处理与有效性检查。
- 透明提示、动态背景或相似 UI 可能造成失败。若真实录像无法达到指标，优先改模板区域、添加不同版本的模板、缩小搜索区域及调整阈值；不擅自改用其他算法。

## 7. 检测策略

### 7.1 逐帧基准（DENSE）

顺序解码所有显示帧，对所有启用模板执行匹配，按显示顺序输出结果。保留明确的已检测未命中状态，与未检测帧区分。用于高精度分析、短暂模式、建立测试基准。

### 7.2 粗细两阶段（COARSE_TO_FINE）

```mermaid
flowchart TD
    A["顺序解码 / 按 PTS 时间间隔抽样"] --> B["模板匹配粗检测"]
    B --> C["按类别形成粗候选窗口"]
    C --> D["前后扩张并合并相交窗口"]
    D --> E["从窗口前可解码位置定位"]
    E --> F["窗口内逐帧精检测"]
    F --> G["必要时扩张边界直至观测到转换"]
    G --> H["去重及按显示顺序归并"]
    H --> I["时序分析 / 对局配对"]
```

按时间间隔抽样：以目标采样时刻为准选取达到该时刻的显示帧，记录实际 PTS；一帧跨越多个采样时刻时只匹配一次。粗检测使用 templates[].coarseThreshold（null/缺省时回退 threshold），仅允许与精检测同样或更宽松的阈值（见 §5.2）；精检测和 DENSE 一律使用 threshold。连续粗命中在候选生成阶段使用与采样间隔相容的时间策略，不能直接使用逐帧的短间隙阈值。

对粗候选区间两端扩展搜索窗口，合并重叠窗口，以可靠 seek 加顺序解码进行逐帧精检测。精检测边界仍有命中时应扩展窗口直到获得边界证据或触及源文件边界/可配置资源限制；未能确定边界时标记不确定，不伪造精确边界。最终事件采用精检测证据；粗检测和未覆盖区间作为诊断保存。

风险：持续时间短于抽样间隔的模式可能完全落在采样点之间，精检测无法找回没有候选的事件。降低采样间隔或使用 DENSE 模式；缺失事件不能以零误检解释为完整识别。抽样减少的是匹配次数，视频依赖仍可能要求逐帧解码。对用户显示扫描覆盖和实际解码/匹配次数。

## 8. 时序分析与对局状态机

### 8.1 命中到事件

单帧结果先按模板聚合，再按 START/END 类别聚合，生成具有 firstHit、lastHit、时间范围、命中数、峰值、来源模板、检测覆盖和确认状态的 PatternInterval。

短间隔合并、最小命中数和最小持续时长均可配置。已检测未命中、未抽样、解码错误是不同状态，不能直接把未知当作阴性证据。连续多个模板可能属于同一显示阶段，需按类别及时间邻近合并，保留原始来源。

确认事件的 anchor 取该配置的 FIRST_HIT 或 LAST_HIT；连续显示阶段最后一帧与显示阶段结束边界是不同概念。锚点、偏移、检测区间与人工修正分别存储。

### 8.2 配对规则

```mermaid
stateDiagram-v2
    [*] --> WaitingStart
    WaitingStart --> InGame: 已确认 START
    WaitingStart --> WaitingStart: 独立 END / 记录缺少开始
    InGame --> WaitingStart: 已确认 END / 生成候选
    InGame --> InGame: 新的独立 START / 保留冲突并重新建立候选
    InGame --> [*]: EOF / 记录缺少结束
    WaitingStart --> [*]: EOF
```

对有序且已确认的事件执行：

| 当前状态 | 事件 | 处理 |
|---|---|---|
| WaitingStart | START | 建立开放候选，进入 InGame |
| WaitingStart | END | 记录 MissingStart，不自动设置视频开头 |
| InGame | END（时间严格在 START 之后） | 建立完整候选，检查有效性，返回 WaitingStart |
| InGame | 新独立 START | 原开放候选标记 MissingEnd/Conflict，新 START 建立暂定候选；受影响候选标记需复核 |
| 任意 | 同时冲突或无效顺序 | 保存证据，标记 Ambiguous，禁止自动导出受影响候选 |
| InGame | EOF | 标记 MissingEnd，等待用户裁决 |

同类短时重复事件优先在事件生成阶段去重。状态机不把后续不相关的 END 强制补给更早候选。异常持续时间、时间边界缺失或相交候选进入待复核集合；明确记录人工新增、删除、修正和裁决来源。

区间状态建议：Complete、MissingStart、MissingEnd、Ambiguous、Invalid、Excluded；另以 ReviewStatus 跟踪自动确认、待复核、人工确认。仅边界有效、无未解决冲突且用户允许的区间可导出。

### 8.3 剪辑边界

设事件锚点为 s、e，有符号偏移为 os、oe，前后保留时间为 pre、post：

    requestStart = s + os - pre
    requestEnd   = e + oe + post

将区间裁剪到已确认的媒体时间范围，并将非帧对齐的时间映射至可解释的显示帧边界（建议开始取达到请求时刻的第一显示帧，结束取达到请求时刻的第一显示帧作为排除边界）。精确模式使用最终选定的半开帧区间；记录请求时间、实际选中帧边界及差值。用户若直接选择包含的末帧，则将 end 设为该帧之后的边界。

与需求 AT-F21 一致：在时间原点为 0、首帧 PTS 对应 0s 的 25 fps 恒定帧率夹具中，时间区间 `[1s,7s)` 包含帧 25 至 174，即半开帧区间 `[25,175)`。这只是已知 CFR 夹具的示例；实际媒体仍按 §4 的时间戳和显示顺序确定边界。

区间合法性：start 严格小于 end；源媒体匹配；边界可定位；不完整或歧义得到明确裁决；扩展造成重叠时提示用户，不自动删除或截短。编辑发生后生成独立 revision。

## 9. FFmpeg 视频切割

### 9.0 流选择及处理策略（streamPolicy）

输出容器及编码能力预检先于写入。每个源流必须有明确 disposition（COPY、ENCODE、EXCLUDE、UNSUPPORTED），按流索引保存于 ClipRequest.streamPolicy；记录原因、是否需要用户确认、目标编码器和输出流映射。禁止无提示丢流或改变用户选定音轨。以下为设计建议默认值，具体容器/编码器支持范围及音频同步容差待 OP-05 验证；支持范围以实际构建为准。

| 源流/属性 | 快速模式建议 | 精确模式建议 | 不兼容或排除处理 |
|---|---|---|---|
| 选定的主视频流 | COPY；可独立解码的 GOP | ENCODE；按选定显示帧区间 | 不能安全复制/编码时失败并建议可行模式；不自动切换 |
| 其他视频流（含封面/附图） | 默认 EXCLUDE | 默认 EXCLUDE | 列明流类型，导出前显式确认排除；首版只支持一个主视频流 |
| 全部选中的音频流（建议默认选中全部常规音轨） | 兼容则 COPY，按统一剪辑原点及包边界处理 | 各自解码、样本级裁剪、重采样、编码 | 每条音轨独立预检；不支持的已选音轨阻止导出，用户可换兼容容器/编码器或明确排除 |
| 用户取消选择的音频流 | EXCLUDE | EXCLUDE | 记录选择与流索引；不因缺音轨而误报错误 |
| 字幕（文本或图像） | 首版默认 EXCLUDE | 首版默认 EXCLUDE | 首版不承诺字幕重定时、裁剪或烧录；检测到字幕列出并确认排除，未确认阻止导出 |
| 附件、数据流、章节 | 首版默认 EXCLUDE | 首版默认 EXCLUDE | 明示不保留；未确认排除阻止导出；未来支持需另行设计时轴/封装兼容性 |
| 流语言、默认标志、标题、色彩/显示相关信息 | 在语义和容器兼容时保留必要信息 | 按新编码参数更新，保留兼容的语言和必要显示信息 | 不适用的元数据不伪造；不能保留的记录警告 |

无音频源可导出纯视频。多音轨保持相对偏移而非逐轨独立归零；输出验证核对选定音轨数量、源到目标映射、首末时间、声明保留的必要属性及同步容差。用户确认排除在任务配置中保存，源流清单或导出策略改变时重新确认。批量自动导出仅对已经确认相同排除策略的任务放行。

streamPolicy 逻辑结构包括 sourceStreamIndex、mediaType、selected、disposition、targetCodec（仅 ENCODE）、reason、requiresConfirmation、confirmed、outputStreamIndex（执行后）。未知或新增流默认 UNSUPPORTED/需裁决，不能默认忽略。

### 9.1 快速模式：Stream Copy

目的为尽可能不重新编码，保留压缩数据。

- 使用 avformat / avcodec C API 进行媒体探测、流选择与 remux；通过 avcodec_parameters_copy 等设置输出流，按容器兼容性配置所需 bitstream filter。
- 以可独立解码的随机访问点及 GOP 依赖确定可执行边界，不能仅凭普通关键帧标志保证开放 GOP 等情况正确。
- 在开始前寻找可用随机访问点；默认建议允许向前对齐以保留期望的开始内容，实际对齐方案及结束端约束应明确提示，用户可改用精确模式。
- 必要时预先读取边界附近压缩包以确定音视频范围。保持解码顺序、PTS/DTS 相互关系及流之间相对时间；使用 av_packet_rescale_ts 等适当换算到输出 time_base，正确交错写包。
- 正确处理容器不支持源编码、时间戳异常、音频包边界、封装约束。无法安全复制时报告不支持，不无提示转为重新编码。
- 输出记录请求区间、预计实际区间、验证后的实际首末显示时间/帧标识、偏差及流保留情况。允许通过重新解码输出及源边界附近帧验证；无法精确映射则标记实际边界不确定。

### 9.2 精确模式：Decode → Trim → Encode → Mux

```mermaid
flowchart LR
    A["源媒体"] --> B["定位至目标之前 / 顺序解码"]
    B --> C["按源显示帧选取半开区间"]
    B --> D["音频解码及样本级裁剪"]
    C --> E["视频像素转换 / 编码"]
    D --> F["音频重采样 / 编码"]
    E --> G["统一时间轴 / 封装"]
    F --> G
    G --> H["输出验证"]
```

- 开始前 seek 到可解码位置，逐帧向前解码；仅保留在选定的半开显示帧区间内的帧，目标结束为排除边界。例如 `[25,175)` 包含帧 25 至 174，排除第 175 帧；与 §8.3 及 AT-F21 一致。处理源 VFR，不强制 CFR 或通过丢帧/补帧来冒充原始显示帧边界一致。
- 视频帧时间相对于统一剪辑原点重新映射到编码器时间基，保留相邻帧显示时间关系；编码时间基需足够精细。遇到编码器/容器无法支持的时间轴时显式拒绝或由用户选择受控转换。
- 音频按同一剪辑时间轴裁剪到有效采样边界，处理重采样、编码缓冲、延迟和尾部填充；以统一时间原点保留选中音轨的相对偏移。输出音频并非要求逐视频帧切割，实际精度受采样及编码容器约束。
- 编码结束正确 flush 编码器并写 trailer；选定的编码器、码率/质量、像素格式及容器组合由配置和可用性检查决定。
- 首版不实现只重编码边界 GOP 的 Smart Rendering；这是可选未来方向。

### 9.3 输出事务与验证

每个 ClipRequest 独立导出到目标目录中的临时文件，检查返回码、是否含有要求的视频/音频流、能否解封装与解码、有效时长、视频边界及音视频时间轴。成功后按无覆盖策略提交到最终路径，失败或取消保留明确状态并清理临时文件或经用户选择保留。

建议支持输出名模板（如 {sourceStem}_match_{index:03d}.mp4），清理 Windows 非法字符、路径冲突与保留名称；禁止输出路径指向源文件。记录 ExportResult 的请求区间、实际区间、输出路径、各流信息、编码参数、错误及警告。多任务失败互不影响。

## 10. 数据模型与模块接口

以下为逻辑接口草案，不是已存在的 C++ 代码或 ABI 承诺。

| 类型 | 核心字段 |
|---|---|
| MediaSource | id、path、文件身份（大小/修改时间/可选哈希）、streams、origin、duration |
| FrameKey | sourceId、streamIndex、optional displayIndex、PTS、timeBase、timestampQuality |
| DecodedFrame | FrameKey、图像视图/所有权句柄、duration、displayTransform |
| GameProfile | id、revision、templates、analysis、temporal、boundary、schemaVersion |
| PatternTemplate | id、eventType、referenceFrame、sourceRoi、searchRoi、assetHash、method、threshold、optional coarseThreshold、scale |
| FrameDetection | frameKey、templateId、score、scoreDirection、bbox、scale、status、phase |
| PatternInterval | eventType、firstHit、lastHit、endBoundary、templateIds、hitCount、coverage、status |
| GameEvent | id、eventType、anchor、intervalId、confirmation、diagnostics |
| MatchInterval | id、sourceId、start/end eventId（可缺失）、start/end frame boundary、status、reviewStatus |
| ClipRequest | id、sourceId、matchId、revision、requested/selected boundaries、mode、streamPolicy（§9.0）、outputPath |
| ExportResult | taskId、status、outputPath、actual boundaries、streams、warnings、timings |
| Project | schemaVersion、sources、profile snapshots、analyses、match revisions、export requests/results |

| 服务接口（逻辑名） | 职责 |
|---|---|
| IMediaReader::probe / readNext / seek | 媒体探测、按显示顺序提供帧、可验证定位 |
| ITemplateMatcher::prepare / match | 预处理模板与匹配目标帧；CPU/GPU 后端同义 |
| IAnalyzer::run | 按策略扫描视频，输出有序证据、覆盖和进度 |
| IEventBuilder::build | 将有序帧检测转为模式区间和事件 |
| IMatchPairer::pair | 对局配对、异常和歧义记录 |
| IClipEditor::apply / undo / redo | 管理区间修订、合法性和人工决策 |
| IVideoExporter::plan / execute | 计算预计导出边界并执行选定模式 |
| IProjectStore::load / save | 校验、持久化及版本迁移 |
| IJobScheduler::submit / cancel / retry | 有限并发、任务隔离及生命周期管理 |

所有服务返回结构化错误或结果，不以空结果同时表示失败和未检测到模式。对超大视频的检测记录可流式写出或分页读取，GUI 不加载全部帧像素。必要时缓存非命中状态的连续覆盖范围，不能丢失已检测/未知的区别。

### 10.1 跨文档术语映射

需求 §4 的业务概念映射如下；同一概念只使用一套边界定义。

| 需求术语 | 设计类型/字段 | 语义 |
|---|---|---|
| 源录像 / 媒体 | MediaSource | 文件身份、流、统一时间原点 |
| 帧标识 / 参考帧 | FrameKey / DecodedFrame 或其持久化来源信息 | 显示顺序及时间戳；不把解码顺序当显示顺序 |
| 游戏配置 | GameProfile | 含版本的不可变任务快照 |
| 模板 / 模板 ROI / 搜索 ROI | PatternTemplate / sourceRoi / searchRoi | 参考像素裁片与目标搜索区域独立 |
| 单帧命中/检测结果 | FrameDetection | 包含明确的命中、未命中及无效/失败状态 |
| 模式区间 | PatternInterval | firstHit、lastHit、endBoundary、覆盖及来源 |
| 游戏事件 | GameEvent | 由模式区间确定的锚点与确认状态 |
| 对局区间 | MatchInterval | 原始事件配对及人工修订后的候选区间 |
| 导出区间 | ClipRequest.requested/selected boundaries | 请求与最终选择的半开区间；ClipRequest 还包含模式和流策略 |
| 实际导出区间 | ExportResult.actual boundaries | 经输出验证的实际边界，可标为不确定 |

### 10.2 公共接口契约

以下仅约束行为，不冻结具体 C++ 签名。服务正常结果用 Result<T> 或等价类型表达，失败返回 Error；错误包含 code、message、taskId/sourceId、可选 streamIndex/FrameKey/字段路径及底层 FFmpeg/OpenCV 诊断。EOF、未命中、空合法结果与失败是不同情况；任务取消为 Cancelled，绝不返回成功或把取消当作 EOF。部分分析成果若保留须带覆盖及 terminal 状态，不视作完整结果。

| 错误类别 | 典型场景与处理 |
|---|---|
| InvalidArgument / InvalidConfig | 参数、ROI、阈值或 schema 非法；任务启动前拒绝并定位字段 |
| InvalidCandidate | 前置条件合法，但所有被评估候选响应均退化或非法，无法取得有效得分；保留状态及原因，不视为命中或正常未命中。存在有效响应但最佳得分未达到对应阈值时应返回正常未命中 |
| Unsupported | 编码器、容器、GPU 后端或媒体特性不可用；报告限制；仅约定 GPU 回退可自动进行 |
| IoError / ResourceExhausted | 文件权限、磁盘不足、读取失败、内存或队列预算耗尽；停止受影响任务并释放资源 |
| DecodeError / EncodeError / MuxError | 媒体处理错误；保存底层错误码及覆盖范围；无法验证时禁止成功导出 |
| TimestampUnreliable | 时间戳或边界不可可靠定位；标记不确定，限制精确导出 |
| Conflict / NeedsReview | 配置修订冲突、区间重叠、未裁决异常或输出路径冲突；不静默覆盖 |
| Cancelled / InternalError | 用户取消或未预期错误；保证终态、清理资源、保留诊断 |

跨边界异常应转成结构化错误；FFmpeg 负返回值、OpenCV 异常及 Windows 错误码不得吞掉。回调只报告不可变事件、进度或结果，不让 worker 同步等待 GUI；预期错误不使用崩溃替代正常控制流。

### 10.3 服务级契约

| 服务 | 输入前置条件与成功结果 | 线程及所有权 / 失败与取消 |
|---|---|---|
| IMediaReader::probe / readNext / seek | 有效只读路径/选定流；probe 返回媒体信息；readNext 区分 Frame、EOF、Error；seek 返回实际定位帧及可靠性 | 一个 reader 会话由一个 worker 独占；DecodedFrame 持有引用计数/独立缓冲，图像视图不得超出持有者生命周期；失败定位不承诺保留原位置，取消关闭会话 |
| ITemplateMatcher::prepare / match | 合法快照和图像格式；prepare 返回不可变模板缓存；match 返回带状态的检测记录；有有效候选时为命中或正常未命中，两者均保留 score/bbox；仅所有候选响应退化或非法时为 InvalidCandidate；配置错误等其他失败独立报告 | 缓存只读共享；每 worker 独立临时 Mat/GPU 缓冲，借用图像仅在持有帧期间；取消在可安全检查点退出，失败与未命中区分 |
| IAnalyzer::run | 已探测源、有效配置快照、策略和资源预算；返回有序检测、覆盖、统计及 terminal 状态 | worker 拥有读取会话与有界队列；取消停止生产/消费并释放队列；部分结果标 Partial/Cancelled，不当作完整扫描 |
| IEventBuilder::build | 单源、同配置、有序且带覆盖状态的检测记录；返回模式区间及事件/冲突列表 | 不访问媒体/GUI；输入不可变，结果独立持有；非法时序返回错误，空事件列表是合法结果 |
| IMatchPairer::pair | 同源、同时间轴、可排序事件；返回候选区间及异常证据 | 纯业务操作；无事件返回空列表，缺失/冲突作为候选诊断，不擅自补齐 |
| IClipEditor::apply / undo / redo | 指定工程、matchId 与期望 revision；返回新修订或 Conflict；撤销重做恢复对应编辑快照 | 编辑命令由应用层串行执行；原分析不可变；修改失败不改变当前修订，未知边界不得提交为自动可导出 |
| IVideoExporter::plan / execute | 源身份、有效半开边界、streamPolicy、目标路径；plan 返回预计边界与能力/裁决要求；execute 返回验证后的 ExportResult | 每导出任务独占媒体/编码上下文及临时文件；执行前重验源和 revision，拒绝失效计划；取消清理或明确留存临时文件，不产生成功标志 |
| IProjectStore::load / save | 可访问路径与合法 schema；load 返回校验后的快照；save 返回成功写入的 revision | 串行化同一工程的写入或使用 revision 检查；独立存储，不依赖 GUI；迁移失败/取消不覆盖原文件 |
| IJobScheduler::submit / cancel / retry | 有效、可序列化任务配置；submit 返回唯一 taskId；cancel 返回已请求/已终止等状态；retry 创建新 taskId | 调度器拥有队列/worker 及取消令牌；每任务恰有一个终态；重复取消幂等；重试不篡改历史结果 |

任务生命周期：Queued → Running → Succeeded / SucceededWithWarnings / Failed；未开始的 Queued 任务可直接进入 Cancelled，Running 收到取消请求后经非终态 Cancelling 进入 Cancelled / Failed，或仅在不可逆提交已经成功完成且满足原成功条件的竞争路径中进入 SucceededWithWarnings（详见详细设计 §12.1）。四种终态为 Succeeded、SucceededWithWarnings、Failed、Cancelled，每个任务仅有一个终态。存在需复核的合法分析结果时可使用 SucceededWithWarnings 并保持业务候选的 ReviewStatus；警告不能掩盖验证失败或不完整结果；需要用户裁决的导出在执行前返回 NeedsReview，不占用运行 worker。取消请求不等于立即停止，GUI 显示 Cancelling 直至清理完成。进度以可确定的已处理媒体时间、帧/任务数或不定进度报告；未知总量不伪造百分比，验证及提交输出前不标 100% 成功。外部库不可中断调用在返回后检查取消。

### 10.4 数据不变量

- 同一检测记录、模式区间、事件、对局、导出请求必须可追溯至相同 sourceId、streamIndex、时间原点及配置 revision；跨视频或跨分析修订不得混配。
- FrameKey 的 displayIndex 可未知，但已有值不因局部 seek 重新编号；所有比较使用可验证的显示顺序与有理数时间轴。无法判定顺序必须有异常状态。
- 模板 ID 在快照内唯一，搜索框与匹配框不得越界；分数有限且方法/方向明确；无效候选不能当命中。
- firstHit 不晚于 lastHit；模式区间 endBoundary 若已知须在末次命中帧之后。有效对局及导出区间必须 start < end，半开语义贯穿接口；缺失边界为 optional，而不是 0。
- 原始检测记录与分析配置不可变，编辑及重新分析生成修订；排除或撤销不删除原证据。
- ExportResult 仅在验证完成且最终输出提交成功时为 Succeeded；不能可靠映射的快速实际边界标 unknown，不以请求值代替；输出路径不等于源路径。

## 11. Win32 GUI 概要

```text
┌─────────────────────────────────────────────────────────────┐
│ 导入视频 | 游戏配置 | 自动分析 | 保存工程 | 导出选中对局      │
├───────────────┬──────────────────────────┬──────────────────┤
│ 视频任务列表  │ 视频预览 / ROI 框选       │ 游戏配置与模板    │
│ 视频 A        │ 可叠加匹配框和得分        │ START / END       │
│ 视频 B        │ 播放、暂停、逐帧、定位    │ 搜索 ROI / 阈值    │
├───────────────┴──────────────────────────┴──────────────────┤
│ 时间轴：原始命中 / 模式区间 / 事件 / 对局区间                 │
│ 开始、结束边界拖动；缩放；定位；新增和删除                    │
├─────────────────────────────────────────────────────────────┤
│ 对局表：编号、起止帧、起止时间、状态、警告、导出选项           │
│ 任务进度、错误日志、取消、重试                               │
└─────────────────────────────────────────────────────────────┘
```

- 预览：当前显示帧、真实时间戳、播放状态、逐帧操作、匹配结果叠加。普通有声播放需与统一媒体时钟同步；后续选择 Windows 音频后端并验证。
- 模板配置：截图、框选模板 ROI、独立搜索 ROI、事件类型、模板列表、试匹配和保存。提供正负样本调试。
- 时间轴：显示未分析覆盖、原始证据、事件锚点、检测区间、人工边界和快速模式预计边界；颜色以外还用形状、标签区分状态。
- 对局表：每行显示完整/不完整/歧义状态，可跳转首末帧、手工调整及确认导出。
- 批量管理：每视频独立 profile 和任务状态，支持一键分析多个文件、选中多个对局导出，错误独立重试。
- 所有界面布局为概要示意，不承诺最终视觉样式；支持 DPI、窗口缩放、键盘操作和 Unicode。

### 11.1 不同屏幕、DPI 与工作区适配

建议 Win32 Per-Monitor V2 DPI Awareness（在实际 Windows 11 客户端版本/构建号验证可用性）；处理 WM_DPICHANGED、WM_SIZE、显示器/工作区变化、最大化和还原。控件布局使用 DPI 无关逻辑单位映射设备像素，不以固定 1920×1080 或 16:9 排版。小工作区可折叠面板、切换单列/标签、滚动及键盘访问；预览保持正确显示比例，不拉伸或裁掉未授权区域。多屏 DPI 变化重算显示矩形和输入逆变换，不改变源 FrameKey、模板 ROI、搜索区域或分析/导出配置。按专项方案验证从 720p 到 4K、不同缩放和跨屏移动；不可用组合明确记录，不宣称实际已通过（NFR-12、OP-06）。

## 12. 并发、性能与 GPU

采用有界生产者—消费者流水线：

    Decode → BoundedFrameQueue → Match Workers
           → OrderedResultBuffer → Temporal Analysis → Result Store

使用显示顺序键整理并行检测结果。已提交的帧必须有完成、失败或取消标记，排序器不能因缺失序号永久等待。GUI 主线程通过 PostMessage 或等效的线程安全调度接收进度；工作线程不得直接操作窗口控件。使用 std::jthread/stop_token 或等效取消机制，队列阻塞可唤醒，任务取消需正常释放媒体资源。

多个文件的分析和导出并发受总 CPU/GPU、内存、磁盘带宽预算限制。避免应用工作线程与 OpenCV 内部线程池、FFmpeg 解码线程过度嵌套。解码帧队列及局部精检测缓存均有上限。

GPU 可选路径独立设计：FFmpeg 硬件解码/编码取决于设备和可用编码器；OpenCV CUDA 模板匹配取决于版本、构建和支持的方法/数据类型。GPU 到 CPU 传输和色彩转换成本计入整体耗时，不能假设零拷贝或必然更快。CPU 与 GPU 使用一致的判定语义；比较阈值附近的数值差异；后端不支持时按 §12.1 的 AUTO/ON 及 CPU 回退许可处理，不允许自动改变质量或识别语义，并记录原因。

### 12.1 平衡运行策略、资源预算及独立硬件后端（DEC-14、NFR-14～17）

默认 BALANCED，在满足正确性、用户选定的识别配置、输出质量与资源上限的候选集合中综合比较墙钟耗时、CPU 时间/利用率、GPU 引擎和 RAM/VRAM，不自动开启未经验证的降采样、抽样、压缩质量变更或 ROI 缩小。运行模式只改变调度、资源限额及允许的已验证等价后端；空间/时间策略和导出参数独立授权并随任务快照锁定。

| 模式 | 设计行为 |
|---|---|
| LOW_RESOURCE | 优先较低资源峰值/并发及 CPU 时间，允许处理更慢 |
| BALANCED（默认） | 在约束内按实测性能和资源成本选择非劣候选，权重/预算待 OP-08 锁定 |
| HIGH_PERFORMANCE | 在相同正确性、输出质量和资源上限内优先缩短处理时间 |
| CUSTOM | 用户设置线程、并发、队列及资源预算和后端；同样校验质量及能力 |

运行配置独立存储（app settings/任务有效快照，不把设备预算硬编码进 GameProfile）。拟支持 maxConcurrentAnalysisJobs、maxConcurrentExportJobs、maxMatchingThreads、decoderThreads、encoderThreads、frameQueueCapacity、memoryBudgetMiB、gpuMemoryBudgetMiB、hardwareDecoding/hardwareMatching/hardwareEncoding、可选 hardwareDevices（分别指定解码/匹配/编码设备）及 allowCpuFallback。数值预算为正整数或允许 auto/null 的字段；AUTO 由能力与已验证候选解析，OFF 为 CPU，ON 为明确请求可用 GPU。ON 的可选设备选择为 null/缺省（能力解析选择适用设备）或用户明确指定的设备 ID；非空设备 ID 仅允许配合对应阶段 ON。指定设备不可用时不静默切换至另一 GPU，按 CPU 回退许可及原质量约束处理，否则明确失败。具体字段定义、设备标识及空值解析见详细设计 §12.4。GPU 启用不应作为可用性前提。

ResourceManager 分配有界任务、工作线程、队列、缓存、响应图及积分图、预览与编码等受控资源，峰值以字节/资源令牌约束；预留第三方库/驱动内部占用，另行测量实际进程 RAM 和 GPU 内存。预算不是可证明的全进程严格上限。压力时优先复用缓冲、降低并发、等待资源或按等价分块算法处理；最小工作集不能满足则明确 ResourceExhausted，禁止静默降质。避免 OpenCV 内部线程、FFmpeg 线程和任务池过度订阅。CPU/GPU 选择基于设备、驱动、编解码器/格式、方法、传输成本、负载及实际同质量测试；独立三开关不要求所有处理使用同一设备。未有可靠测试时使用保守 CPU 路径和有界预算，而不是宣称 AUTO 最优。

优化优先顺序：用户授权的局部 ROI、共享预处理、模板/响应工作区复用、等价的退化检查与分块匹配、有界调度和低拷贝；空间/时间降采样在独立验证与授权后比较；GPU 硬件解码/匹配/编码分别测量端到端收益。所有实际后端、预算、候选选择原因、降级/失败、匹配数、资源和耗时记录供复现；测量缺失不填零。专项方案定义平衡策略、兼容矩阵、质量门禁和基准，实际阈值/权重/硬件支持待 OP-06/08 验证。

## 13. 持久化、日志与复现

- 游戏配置和工程均包含 schemaVersion。使用相对资产路径，资源以无损图片与哈希标识；保存采用临时文件加校验替换，防止中途退出破坏工程。
- 不复制整个源录像；默认记录路径与源身份。移动或变更源文件后提示重定位，身份不一致时检测和导出缓存失效。
- 每次分析保存 profile 快照、模板哈希、算法/参数、版本、采样覆盖、原始检测、事件、对局候选与耗时。
- 人工修改作为独立修订记录，与原始分析证据关联。重新分析产生新 revision，禁止静默覆盖手工边界。
- CSV/JSON 交换包含媒体身份、时间单位、半开区间语义、开始/结束帧或时间戳、状态。导入时进行范围、版本、时间基及源匹配检查。
- 日志按任务记录解码失败、异常 PTS、ROI 无效、退化模板、状态冲突、取消及导出失败，不默认输出不必要的媒体像素或上传资料。

### 13.1 配置与工程版本兼容、迁移策略

profile、工程、交换格式和分析缓存各有独立的 schemaVersion；文档版本 v0.4 不等于数据 schemaVersion 4。目前 schema v1 只是设计，尚不存在已发布数据迁移任务。

| 读取情形 | 处理 |
|---|---|
| 当前受支持 schemaVersion | 严格校验必需字段及值域；对已定义的可选字段使用明确缺省（例如 coarseThreshold 缺省 = threshold） |
| 已支持的旧版本 | 以确定性逐版本迁移函数 vN→vN+1 转换内存副本；每步校验，记录来源版本、迁移版本及必要警告；保持 ID、源身份、时间戳与人工修订语义 |
| 无 schemaVersion、未知旧版本、未知枚举或非法必需字段 | 返回 InvalidConfig / Unsupported；不猜测版本或用默认值掩盖损坏；提供重新创建或显式修复提示 |
| 新于程序支持的版本 | 不解释不认识的字段并重写；拒绝正常打开/编辑，可显示文件版本与升级提示；原文件保留 |
| 迁移失败、资产缺失、保存中断 | 原文件及资产不得被覆盖，给出原因；清理临时数据或明确记录恢复路径 |

当前版本允许明确声明的向前扩展字段进入 extensions 容器并原样保留；其他未知字段应报出，不能静默丢弃。迁移只在用户选择保存时生成新文件/版本，先备份或保留原件，再通过同目录临时文件、校验、原子替换提交。若版本升级改变检测语义、模板哈希、时间轴或媒体身份，则旧分析缓存失效但人工修订和证据保留、标记待重新验证。单元测试包括同版本往返、缺省字段、旧版本夹具（有后续实际版本时）、新版本拒绝、损坏数据及中断恢复（AT-F04/F11/F26、AT-N09）。

## 14. 测试及验收计划

| 层级 | 主要用例 |
|---|---|
| 单元：vision | 已知位置匹配、阈值上下、尺寸/通道差异、低方差、ROI 越界、多尺度、无匹配、颜色相似模式 |
| 单元：temporal | 连续命中去重、缺失起止、同类重复、冲突、间隙、重叠、最短/最长时长、EOF、未抽样区别 |
| 单元：time | 非零起始 PTS、有理数换算、VFR、重复 PTS、半开区间、最后一帧、边界偏移 |
| 单元：storage/editing | 配置校验、相对路径、损坏工程、版本迁移、撤销重做、人工修订保留 |
| 集成：media | CFR/VFR、B 帧、seek、flush、长视频、解码错误、显示变换、Unicode 文件路径 |
| 集成：export | 快速模式边界偏差、精确模式首末帧、视频帧数、音轨同步、兼容性、取消与临时文件 |
| 集成：batch | 多视频独立配置、单任务失败、并发取消、重复文件名、资源限制 |
| GUI | 截图/ROI 坐标变换、高 DPI、时间轴定位、人工裁决、预览与导出 |
| 性能 | 解码、匹配、时序、导出、端到端耗时；峰值 RAM/显存；CPU 与 GPU；逐帧与粗细策略 |
| 真实录像 | 按人工标注评估事件 Precision/Recall/F1、配对率、区间 IoU、帧/时间定位误差 |

合成测试视频应使用可识别的帧编号、已知模式区间及音频同步标记，验证精确导出确实保留目标显示帧，不仅比较文件时长。真实录像按场次拆分调参与独立测试集；报告抽样漏检及不完整对局，不把 GUI 示例当作算法验证。

验收以 [需求分析](REQUIREMENTS.md) §12「需求追踪与自测」的 AT-Fxx、AT-Nxx 及 AT-R01 为准。本节仅记录测试组织，不维护第二份重复的 FR/NFR 矩阵。

### 14.1 夹具、覆盖及真实样本计划

| 夹具/测试组 | 内容 | 对应自测 |
|---|---|---|
| T-VIS | 非恒定小模板和已知坐标嵌入、不同尺寸、相似负样本、常量模板；独立计算参考响应与坐标 | AT-F05/F06/F17/F18/F19 |
| T-MEDIA | 已知显示帧编号和 PTS 的 CFR/VFR、非零起始 PTS、B 帧、关键帧/GOP、坏文件；两条含同步信号的音轨，另有字幕/附件夹具 | AT-F01/F02/F03/F10/F23/F24 |
| T-EVENT | 合成长/短模式、缺失边界、连续命中、同类重复、冲突、未覆盖、重叠；预先保存真值 | AT-F07/F08/F09/F20/F21/F22 |
| T-APP | 两 profile、两源录像、损坏工程、不同 schema/字段、人工修订、Unicode/长路径、并发失败和取消 | AT-F04/F11/F12/F13/F25/F26/F27、AT-N05/N06/N07/N09 |
| T-ENV | CPU-only 干净环境及支持的 GPU；短/长视频、有界队列、离线运行、依赖和包清单 | AT-F16、AT-N01/N02/N03/N04/N08/N10 |
| T-METRICS | 人工构造事件真值与预测，已知 TP/FP/FN、边界误差、计时及零分母情形 | AT-F14 |
| T-REAL | 待收集真实游戏录像及标签，独立调参/测试，DENSE 与 COARSE_TO_FINE 对比 | AT-R01（BLOCKED） |

真实样本获取及标注计划：

1. 使用用户自有或获许可的游戏录像，按文件身份/哈希登记；记录游戏版本、语言、分辨率、帧率/时间基、录制方式、场次、画面变化和失败样本。不将录像默认提交至公开仓库。
2. 每局人工查看视频并记录 START/END 的首次及末次显示帧与 PTS、用户期望的剪辑边界、匹配证据、歧义标志；对缺失边界使用 unknown，记录负样本片段。标签保留原媒体身份及工具版本。
3. 按源录像/场次拆分开发调参集及最终独立测试集；相邻帧、同一局及其衍生裁片不能跨集合。记录样本规模、拆分种子/名单和理由；优先包含不同分辨率、压缩、模式持续时间、胜负/其他结局与相似负样本。
4. 调参集用于模板选取、ROI、阈值、尺度、去抖、采样频率；锁定配置 revision、事件匹配容差、误差统计口径、样本规模及目标值后才运行最终测试集。没有足够样本时标记限制，不以训练/调参集替代最终结果。
5. 依需求 §9 报告 START/END 各自 TP/FP/FN、P/R/F1、配对率、区间 IoU、帧和时间误差、抽样漏检及运行耗时；保存环境、输入、配置与结果的版本信息。按锁定指标判定，未达标保留失败证据。

AT-F06 中参考分数数值容差、AT-F24 中编码时间基/音频容差、AT-N04 的资源和响应预算分别在实现测试前根据夹具、支持范围及 OP-04/05/08 锁定并记录，不能事后放宽来通过。冻结基线时未完成软件验收；后续执行记录见 PROGRESS 和需求 §12。真实录像缺失时只能进行合成基准和工程验证，不能宣称真实识别准确率达标。

### 14.2 分辨率兼容及性能专项验证

参见 [PERFORMANCE_TEST_PLAN.md](PERFORMANCE_TEST_PLAN.md)，R01～R18 表示输入录像尺寸夹具（R01～R14 首轮目标，R15～R18 扩展），G01～G05 与 S01～S06 分别表示 GUI/DPI、模板/空间场景，PT-01～PT-11 表示测试组，AT-* 表示需求验收用例。专项方案 §4.2～4.3 给出夹具→测试组→验收用例的多对多覆盖和 AT-N11～N17 的反向导航；不另立验收状态台账。原生 DENSE CPU 是识别正确性对照，实际人工/合成标注是真值；输出以相同选定区间、显示属性及已锁定质量条件比较，避免把速度提升建立在丢帧、降分辨率或降低编码质量上。分别验证解码、识别、GUI、快速复制、精确导出和后端/硬件能力，未测/不支持/受资源限制分开记录。性能报告含环境、工作负载、参数、阶段及墙钟耗时、CPU 及 GPU 引擎、RAM/VRAM、识别精度和输出质量；同机可复现重复试验，不预承诺绝对内存或速度。实际平衡参数与质量阈值按 OP-05/06/08 在测试前锁定。

## 15. 开发路线与阶段门

阶段保持 P0～P8，面向 AI Agent 的可执行任务分解、依赖关系、完成条件见 [ROADMAP.md](ROADMAP.md)；任务状态及交接证据见 [PROGRESS.md](PROGRESS.md)。两者不重复维护需求 §12 的 AT 验收状态或 §11 的 OP 状态。Windows 11 真实运行证据为强制验收条件；CI 编译、Windows Server、WSL 或其他 OS 不可替代。

| 阶段 | 主要成果 | 通过条件 |
|---|---|---|
| P0 需求与概要设计 | 四份需求/设计/专项文档、ROADMAP、PROGRESS | 确认业务范围、技术栈与主要设计；追踪及自测定义齐全，未决参数保留；DF-01-2026-12-08 已由用户明确冻结，并另行授权开始代码实现；保留未关闭 OP |
| P1 工程基础及媒体验证 | Windows 11 开发环境盘点、CMake、依赖、FFmpeg RAII、解码、PTS、seek | 真实 Windows 11 客户端原生构建及运行 smoke 有证据；可读取 CFR/VFR、逐帧定位；基础测试及 AT-F01/F02 的媒体子项通过，记录 OP-06/07 初始工具链和依赖；执行 PT-01/03 媒体尺寸与遥测基础子项 |
| P2 模板匹配可行性 | 配置、ROI、CPU 匹配、试匹配、合成样本及真实样本评估 | AT-F06/F17/F19 的算法子项通过；真实样本可行性需 OP-01/02，未取得样本时合成子项可完成、真实结论阻塞；执行 PT-02/04 原生及空间适配匹配基准 |
| P3 检测与时序 | DENSE、COARSE_TO_FINE、事件、对局及异常 | AT-F07/F20/F21/F22 的业务子项通过；游戏默认参数待 OP-02/03；执行 PT-05 粗细策略精度/工作量比较 |
| P4 导出 | FFmpeg C API 快速与精确模式、音视频时间轴 | AT-F10/F23/F24/F27 的核心导出用例通过；锁定 OP-04/05 支持范围、边界及同步容差；执行 PT-06 输出分辨率与同质量比较 |
| P5 Win32 GUI | 预览、截图、ROI、时间轴、人工修正、导出 | 在实际 Windows 11 客户端完成 GUI 单视频工作流；AT-F03/F05/F08/F09/F18 及相关 GUI 子项通过；执行 PT-07 显示器/DPI 与坐标自测 |
| P6 批量和持久化 | 工程管理、多游戏、多任务、取消、重试 | AT-F04/F11/F12/F13/F25/F27、AT-N05/N07/N09 的工程及批量子项通过；满足全部 P0 自测（尚未锁定的真实参数用合成/工程子项区分）；执行 PT-08 有界资源、模式与批量压力测试 |
| P7 评估与加速 | 真实录像基准、性能优化、可选 GPU、结果交换 | AT-F14/F16/F26、AT-N03/N04、AT-R01；锁定 OP-01/02/03/06/08，满足或如实报告偏离目标；CPU 无 GPU 可工作；执行 PT-09/10 后端及真实录像平衡策略评估 |
| P8 发布准备 | 依赖审查、构建复现、打包和用户说明 | 按 §17 在干净 Windows 11 客户端用 Release 包完成 AT-N01/N02/N03/N07/N10 与全部适用回归；OP-07 关闭，未通过发布门禁不得发布；执行 PT-11 回归及条件化支持矩阵 |

优先完成 P1/P2 的关键技术验证，不应先投入大量 GUI 开发而未验证录像模式是否稳定。用户已于 2026-12-08 授权按冻结基线开始实现；实际任务、构建和测试进展见 PROGRESS，本文阶段门不随开工自动通过。

## 16. 参考资料与已知风险

官方技术文档（实现阶段按锁定版本核对 API）：

- [OpenCV Template Matching 教程](https://docs.opencv.org/4.x/de/da9/tutorial_template_matching.html)
- [OpenCV 模板匹配接口](https://docs.opencv.org/4.x/df/dfb/group__imgproc__object.html)
- [FFmpeg 库 API](https://ffmpeg.org/doxygen/trunk/index.html)
- [FFmpeg 示例程序](https://ffmpeg.org/doxygen/trunk/examples.html)
- [Win32 桌面应用文档](https://learn.microsoft.com/en-us/windows/win32/)

此前调研的参考项目（仅参考其公开设计，不意味着已验证或允许复制源码）：

- [auto-cut-video-template-matching](https://github.com/rohsyl/auto-cut-video-template-matching)：开始/结束模板及扫描到剪辑的业务流程。
- [Rushcut](https://github.com/RFingAdam/rushcut)：ROI、匹配区间和相邻结果合并的设计思路。
- [Video Frame Matcher](https://github.com/dariustb/video-frame-matcher)：C++ 视频图像搜索工具。
- [FindFrame](https://github.com/Gunbard/FindFrame)：参考图像搜索及匹配结果展示。
- [LosslessCut](https://github.com/mifi/lossless-cut)：剪辑区间、时间轴、快速导出与交互参考。

### 16.1 风险与开放项对应

开放问题的状态、阻塞阶段、关闭条件统一维护在 [需求分析](REQUIREMENTS.md) §11「开放问题及闭环」，本表只说明设计风险与缓解方法，不再维护独立状态。风险仍待验证。

| 开放项 | 设计风险 | 缓解和验证落点 |
|---|---|---|
| OP-01 | 缺真实游戏录像，固定模式可能不稳定 | §5/6/14.1 多模板、负样本与独立测试；P2 真实可行性、P7 验收阻塞 |
| OP-02 | 阈值、尺度、ROI/有效区域、画幅及空间/时间降采样可能造成漏检 | §5.2/5.3/6/7 参数校验、DENSE 原生基线及专项 PT-02/04/05 |
| OP-03 | 画面出现时间不等于实际对局边界，时序事件易歧义 | §8 首末命中及偏移、异常复核、半开区间、自测锚点 |
| OP-04 | VFR、B 帧、开放 GOP 及异常时间戳造成切割偏差 | §4/9 时间基、独立解码、关键帧对齐与实际边界验证；限制不可靠定位 |
| OP-05 | 编码器/容器、多音轨、音频延迟、奇数尺寸/显示属性或质量不兼容 | §9 与 §5.3 逐流预检、输出属性/同质量/同步验证（PT-06） |
| OP-06 | Windows 11 发行版/构建号/架构与真实运行环境、DPI、多屏、Unicode 长路径、编解码/GPU/遥测能力差异 | §4/11.1/12.1/17 CPU 独立、Windows 11 原生构建/GUI/部署证据、支持矩阵、能力检测与回退 |
| OP-07 | FFmpeg/OpenCV/其他依赖构建选项与分发许可限制 | §17 依赖及许可清单、发布前核对实际包，未关闭不发布 |
| OP-08 | 样本量、标注容差、平衡权重、资源/性能与质量预算不确定 | §12.1/14.1/14.2 锁定预算、质量门禁、独立评估与专项基准 |

## 17. 部署、打包及许可证审查

### 17.1 部署方案（待工程验证）

首版必须在 Windows 11 客户端正常运行（DEC-15）；建议先验证 x64 原生桌面包与便携目录/ZIP，后续再考虑安装程序。具体 Windows 11 发行版/构建号、架构与依赖支持范围按 OP-06 实测，不将其他系统或架构列为本轮必须支持的平台。运行包仅包含可执行程序、需要分发的依赖 DLL/运行库及文档/资源，不要求用户安装 Python、YOLO、ffmpeg.exe 或 GPU。实际链接方式（静态/动态）由构建和许可审查决定，不预先承诺。

- P1 锁定 MSVC、CMake、依赖获取方式及 CPU 构建选项，记录版本、来源、编译器架构、FFmpeg/OpenCV 库 ABI 与运行时要求。GPU 构建单独标记可选依赖，不阻塞 CPU 包。
- 使用受控 DLL 搜索路径及实际包内兼容库；启动时检查必要 DLL、编码器/解码器、可选硬件能力，明确缺失项。Windows Unicode 文件 API 与 FFmpeg 路径编码转换须验证；长路径需要满足程序 manifest、系统配置及依赖能力，否则明确拒绝。
- 在真实、干净 Windows 11 客户端（物理机或实际运行 Windows 11 的 VM，记录局限）用 Release 部署包执行 AT-N01/N02/N03/N07；不预装开发工具，不要求专用 GPU，三个媒体/匹配 GPU 后端 OFF。验证启动、导入、预览、模板 ROI、匹配分析、复核、快速/精确导出、批量和错误提示；记录真实 OS/构建号/架构、包哈希、命令、测试结果。仅 Windows Server CI/WSL/Linux 编译或运行不算 Windows 11 运行验收。包说明记录经验证的 Windows 11 版本、架构、编码及路径支持范围，不宣称未测试的平台受支持。
- 发布包记录软件版本、代码提交、依赖清单及构建配置、包校验值、已知限制；自用开发构建和可分发包区分。

### 17.2 许可证与分发门禁（OP-07 / AT-N10）

不假定公开源码可任意复制或分发，不预设项目许可证，也不以库名称直接判断完整构建的许可义务。FFmpeg 实际启用组件、构建配置、编码器及链接方式可能改变分发条件，须核对实际版本。

1. P1 建立依赖清单：项目名、版本/提交、来源、实际许可证文本、构建选项及链接方式。记录 FFmpeg configure/build 信息、OpenCV 启用模块、第三方编解码器及间接分发依赖。
2. 引入、升级依赖或改变构建/链接选项时复核其许可及分发限制；未发现明确许可的参考仓库仅借鉴思想，不复制其代码或资源。
3. P8 根据实际包内容确定适用的许可证声明、版权通知、源代码或其他必要材料及提供方式；核对项目许可证兼容性，明确任何需要额外确认的编解码器或分发限制。
4. 按 AT-N10 将实际包与清单和材料逐项核对；保留审查记录。存在未解决限制、缺少所需材料或许可证未确定时阻止正式分发。仅本地开发测试不等于已获发布许可。

此处规定审查流程和发布门禁，不作最终法律许可结论。冻结基线时尚未确定项目许可证或验证部署包；实际构建记录见 PROGRESS，开发构建不代表发布门禁通过。


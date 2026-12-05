# 概要设计

- 项目名称：auto-cut-game-video
- 文档版本：v0.1
- 需求基线：[需求分析](REQUIREMENTS.md)
- 阶段：概要设计，尚未实现或验证
- 范围：Windows 本地录像的模板匹配、时序分析、交互式复核及自动视频切割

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

不引入 YOLO、ONNX Runtime、PyTorch 或 Python 运行时。不通过 shell 或 ffmpeg.exe 执行应用的核心视频处理。GPU 为独立可选能力，CPU 基线始终保留。依赖版本由正式开发阶段锁定，许可证及分发要求单独审查。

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

核心数据链：VideoSource → DecodedFrame → FrameDetection → PatternInterval → GameEvent → MatchInterval → ClipRequest → ExportResult。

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
- 解码器输出经统一的显示方向、像素和色彩转换得到分析图像；预览和模板采集须采用同一坐标约定。支持可变尺寸或格式变化时应重新校验配置并记录。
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
      "scaleMode": "REFERENCE_SIZE",
      "scales": [1.0]
    }
  ],
  "analysis": {"mode": "DENSE", "coarseHz": 5, "refineMarginMs": 1500},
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

## 6. OpenCV 模板匹配设计

### 6.1 算法

对每个启用模板 T、候选帧图像 I 及其搜索区域 R：

1. 对模板和目标搜索图像应用一致的色彩转换、灰度化等预处理；默认灰度，必要时保持 BGR 以区分颜色不同的标识。
2. 按配置计算模板的目标尺度，对每个合法候选尺度缩放模板；预计算并缓存模板图像。
3. 校验模板非空、类型与通道一致、尺寸不超过搜索 ROI、方差满足方法要求。
4. 调用 cv::matchTemplate(searchImage, scaledTemplate, response, method) 计算响应图。
5. 用 cv::minMaxLoc 提取最优位置和分数；将位置从搜索 ROI 坐标变换回完整目标帧。
6. 根据方法与模板独立阈值判断命中，保留最佳得分、尺度、匹配框和失败原因。若需要诊断多个峰值，可在响应图上提取局部极值并去重，但首版事件识别只需每模板最优候选。

基线使用 TM_CCOEFF_NORMED，即对模板和对应图像块去均值后的归一化相关：

    r(x,y) = sum(T' * I') / sqrt(sum(T'^2) * sum(I'^2))

其中 T' 和 I' 分别是模板与候选图像块的去均值结果，r 越大越相似。模板与候选块的方差退化时，归一化相关没有可靠判别意义，必须通过低纹理检查及有限性检查拒绝退化分数；不得把库返回的异常高分直接当成命中。

备选仍属于 OpenCV 模板匹配的 TM_CCORR_NORMED、TM_SQDIFF_NORMED；对于 SQDIFF 类使用分数越小越相似的判据。不同方法的得分、不同模板的分数不能直接视为同一概率尺度。首版不实现 mask，后续若实现则需验证所用 OpenCV 版本、匹配方法及 GPU 后端的 mask 支持情况。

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

按时间间隔抽样：以目标采样时刻为准选取达到该时刻的显示帧，记录实际 PTS；一帧跨越多个采样时刻时只匹配一次。粗检测可使用较宽松阈值，但需单独配置及验证。连续粗命中在候选生成阶段使用与采样间隔相容的时间策略，不能直接使用逐帧的短间隙阈值。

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

区间合法性：start 严格小于 end；源媒体匹配；边界可定位；不完整或歧义得到明确裁决；扩展造成重叠时提示用户，不自动删除或截短。编辑发生后生成独立 revision。

## 9. FFmpeg 视频切割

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

- 开始前 seek 到可解码位置，逐帧向前解码；仅保留在选定显示帧区间内的帧，目标结束为排除边界。处理源 VFR，不强制 CFR 或通过丢帧/补帧来冒充原始显示帧边界一致。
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
| PatternTemplate | id、eventType、referenceFrame、sourceRoi、searchRoi、assetHash、method、threshold、scale |
| FrameDetection | frameKey、templateId、score、scoreDirection、bbox、scale、status、phase |
| PatternInterval | eventType、firstHit、lastHit、endBoundary、templateIds、hitCount、coverage、status |
| GameEvent | id、eventType、anchor、intervalId、confirmation、diagnostics |
| MatchInterval | id、sourceId、start/end eventId（可缺失）、start/end frame boundary、status、reviewStatus |
| ClipRequest | id、sourceId、matchId、revision、requested/selected boundaries、mode、streamPolicy、outputPath |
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

## 12. 并发、性能与 GPU

采用有界生产者—消费者流水线：

    Decode → BoundedFrameQueue → Match Workers
           → OrderedResultBuffer → Temporal Analysis → Result Store

使用显示顺序键整理并行检测结果。已提交的帧必须有完成、失败或取消标记，排序器不能因缺失序号永久等待。GUI 主线程通过 PostMessage 或等效的线程安全调度接收进度；工作线程不得直接操作窗口控件。使用 std::jthread/stop_token 或等效取消机制，队列阻塞可唤醒，任务取消需正常释放媒体资源。

多个文件的分析和导出并发受总 CPU/GPU、内存、磁盘带宽预算限制。避免应用工作线程与 OpenCV 内部线程池、FFmpeg 解码线程过度嵌套。解码帧队列及局部精检测缓存均有上限。

GPU 可选路径独立设计：FFmpeg 硬件解码/编码取决于设备和可用编码器；OpenCV CUDA 模板匹配取决于版本、构建和支持的方法/数据类型。GPU 到 CPU 传输和色彩转换成本计入整体耗时，不能假设零拷贝或必然更快。CPU 与 GPU 使用一致的判定语义；比较阈值附近的数值差异，若后端不支持则回退 CPU 并记录原因。

## 13. 持久化、日志与复现

- 游戏配置和工程均包含 schemaVersion。使用相对资产路径，资源以无损图片与哈希标识；保存采用临时文件加校验替换，防止中途退出破坏工程。
- 不复制整个源录像；默认记录路径与源身份。移动或变更源文件后提示重定位，身份不一致时检测和导出缓存失效。
- 每次分析保存 profile 快照、模板哈希、算法/参数、版本、采样覆盖、原始检测、事件、对局候选与耗时。
- 人工修改作为独立修订记录，与原始分析证据关联。重新分析产生新 revision，禁止静默覆盖手工边界。
- CSV/JSON 交换包含媒体身份、时间单位、半开区间语义、开始/结束帧或时间戳、状态。导入时进行范围、版本、时间基及源匹配检查。
- 日志按任务记录解码失败、异常 PTS、ROI 无效、退化模板、状态冲突、取消及导出失败，不默认输出不必要的媒体像素或上传资料。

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

验收以 [需求分析](REQUIREMENTS.md) 的需求和非功能指标为准。未提供真实游戏录像时只能进行合成基准和工程验证，不能宣称真实识别准确率达标。

## 15. 开发路线与阶段门

| 阶段 | 主要成果 | 通过条件 |
|---|---|---|
| P0 需求与概要设计 | 本文档和需求文档 | 确认业务范围、技术栈与主要设计；未决参数保留 |
| P1 工程基础及媒体验证 | CMake、依赖、FFmpeg RAII、解码、PTS、seek | 可读取 CFR/VFR、逐帧定位；基础测试通过 |
| P2 模板匹配可行性 | 配置、ROI、CPU 匹配、试匹配、合成样本及真实样本评估 | 模板定位与得分正确；真实样本可用性按样本条件报告 |
| P3 检测与时序 | DENSE、COARSE_TO_FINE、事件、对局及异常 | 合成事件序列、漏检和缺失事件测试通过 |
| P4 导出 | FFmpeg C API 快速与精确模式、音视频时间轴 | 输出可解码；边界、同步和安全性测试 |
| P5 Win32 GUI | 预览、截图、ROI、时间轴、人工修正、导出 | 完成端到端单视频工作流 |
| P6 批量和持久化 | 工程管理、多游戏、多任务、取消、重试 | 批量及恢复测试，原始文件不修改 |
| P7 评估与加速 | 真实录像基准、性能优化、可选 GPU | 满足或如实报告偏离验收目标；CPU 无 GPU 可工作 |
| P8 发布准备 | 依赖审查、构建复现、打包和用户说明 | 完整回归，许可证及部署要求确认 |

优先完成 P1/P2 的关键技术验证，不应先投入大量 GUI 开发而未验证录像模式是否稳定。所有开发阶段均为后续计划，本轮不创建代码或构建任务。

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

主要风险：实际游戏截图与负样本缺失，检测阈值/模板尺寸/持续时间未校准；抽样可能漏检；模式语义不一定等于真实对局边界；VFR/开放 GOP/时间戳异常和音频延迟使切割复杂；GPU 支持与分发许可证受构建及部署环境约束。上述风险均需在阶段验收中验证或显式限制支持范围。

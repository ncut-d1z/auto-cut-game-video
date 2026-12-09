# 项目开发进度

- 项目：auto-cut-game-video
- 文档版本：v0.13
- 初始化日期：2026-12-08
- 最近更新：2026-12-09（Asia/Singapore）
- 任务定义：[ROADMAP.md](ROADMAP.md)
- 验收权威入口：[需求 §12](REQUIREMENTS.md)；开放项权威入口：同文件 §11；详细设计导航：[DETAILED_DESIGN.md](DETAILED_DESIGN.md) §15.1
- 说明：本文件为唯一实施任务状态及交接台账，不复写 AT 的通过条件或 OP 状态；路线图任务数量不代表代码量或工时。每次任务变更及时更新日期、表格、证据与交接。

## 1. 当前快照

- 当前阶段：P0 文档准备完成；P1 工程基础及媒体验证已按用户指令开始。
- 授权及基线：用户于 2026-12-08（Asia/Singapore）明确要求将 ROADMAP/PROGRESS 移至 docs、冻结四份文档并开始代码实现；DF-01-2026-12-08 为冻结基线（详见详细设计 §16.1）。冻结前 HEAD：[e3778477](https://github.com/ncut-d1z/auto-cut-game-video/commit/e3778477e12701595101ac14fc5eef7185717848)。首次冻结记录与本次文档迁移在同一提交，不填尚不存在的自指 SHA。
- 当前实现：P1-T05-S01～S03宿主工程子项完成；S04保留精确查找、独立证明定位、真实时间异常及受限首呈现参考采用。本轮新增 `verifyEndOfMedia`，把真实EOF的可靠完整解码索引与原生有限Matroska/唯一普通FFV1视频Block逐条对应，以显式正末BlockDuration确认选定视频排除末边界；通过私有事务补写最后record及原生证据。`boundaryAtOrAfter` 区分真实FrameKey与EndOfMedia，超过已验证尾端明确拒绝。共同原点/revision不升级，音频尾端和完整时间线未因此获证；S04及父P1-T05保持IN_PROGRESS，见§4.1。
- P1～P8 实现/验证完成：0/40（0% 按任务数量）；P0 文档/过程完成 3/3。开始实施不等于任一软件任务完成或 AT 通过。
- 实际验证宿主：Debian GNU/Linux 13 x86_64，GCC14.2.0、CMake4.5.1、FFmpeg7.1.5 / OpenCV4.10。2026-12-09恢复重置后的临时工作目录，18个固定宿主包大小/SHA匹配，独立55127bc Debug基线16/16；本轮Ninja实际为1.13.0.git.kitware.jobserver-pipe-1，历史1.13.2记录保留。未取得Windows11/MSVC/SDK/PowerShell或Windows vcpkg pin运行证据；环境恢复与新矩阵分别见[视频末边界证据](evidence/2026-12-09-p1-video-end.md)，依赖来源见[原依赖记录](evidence/2026-12-08-p1-dependencies.md)。
- 下一步：继续P1-T05-S04，补完整时间线审计规则、更广容器/编解码器的原生时间及视频/音频尾端、priming/CodecDelay证据；现有首呈现参考和单视频末边界保持各自范围，未知时间不补造。有状态预览游标、Windows11原生/固定vcpkg及长录像打开/索引/定位成本独立补证。继续按用户要求小增量提交推送并回读核验。
- 原始真实录像/模板：尚未指定，OP-01/02/03/08 保留；不阻止 P1/P2 合成工程工作。其他开放项见需求 §11。
- 实际测试：本视频末边界检查点完整媒体Debug/Release各17/17 CTest通过；ASan/UBSan通过15/15（core两项、media十三项，关闭bootstrap/依赖smoke），九条configure/build/ctest命令全部exit0。新增end boundary10组346检查及其余既有测试在三配置回归；69份源码/构建输入在最终验证前后SHA256一致。独立夹具Debug/Release各16实际输入、96帧、1,004项检查和917,280像素字节；另有21项原生结构探针，分别记录而不冒充生产解码覆盖。核心独立配置仍3项，既有时间oracle结果保留为历史，未声称本轮重跑。LeakSanitizer关闭未验证，宿主第三方共享库未重新插桩；[当前证据](evidence/2026-12-09-p1-video-end.md)及历史原点采用16/16、16/16、14/14记录并存，完整AT状态仍以需求矩阵为准。

## 2. 状态定义及维护规则

| 状态 | 定义 |
|---|---|
| NOT_STARTED | 未开始，或尚未具备执行授权/前置条件；并非断言失败 |
| IN_PROGRESS | 正在实现或验证，未满足全部完成条件 |
| BLOCKED | 已识别具体外部/技术阻塞，记录证据、影响、可并行工作及解除条件 |
| WAITING_USER | 必须由用户确认；不得擅自替代决策 |
| DONE | 路线图该任务的全部适用完成条件已满足且有实际证据；文档任务可只需文档核验 |
| N/A | 经确认确实不适用的任务/可选子项，记录理由及依据；不得用来规避强制需求 |

任务失败后保留失败记录，更新为 IN_PROGRESS（可修复）或 BLOCKED；不能直接改为 DONE。已 DONE 若回归失效或上游修改影响结果，保留历史并重新打开任务。单项 AT 状态由需求 §12 维护；PROGRESS 仅引用验收证据。任务依赖及阶段门按 ROADMAP 判断；没有授权或未满足前置依赖不开始编码。

## 3. 阶段统计

| 阶段 | 任务数 | DONE | 阶段状态 | 说明 |
|---|---:|---:|---|---|
| P0 | 3 | 3 | DONE | 四份文档已冻结为 DF-01-2026-12-08，实现授权已记录 |
| P1 | 6 | 0 | IN_PROGRESS | 16个工程子项为10 DONE、5 BLOCKED、1 IN_PROGRESS；新增原生FFV1视频末边界及EOF ceil查询，完整时间线/更广尾端及Win11待补 |
| P2 | 5 | 0 | NOT_STARTED | 未开始，按路线图依赖推进 |
| P3 | 5 | 0 | NOT_STARTED | 未开始，按路线图依赖推进 |
| P4 | 6 | 0 | NOT_STARTED | 未开始，按路线图依赖推进 |
| P5 | 5 | 0 | NOT_STARTED | 未开始，按路线图依赖推进 |
| P6 | 4 | 0 | NOT_STARTED | 未开始，按路线图依赖推进 |
| P7 | 5 | 0 | NOT_STARTED | 未开始，按路线图依赖推进 |
| P8 | 4 | 0 | NOT_STARTED | 未开始，按路线图依赖推进 |

## 4. 实施任务台账

下表任务 ID 与 ROADMAP 一一对应。证据引用优先使用可复查的 Git commit/PR、实际命令日志及结果文件；工程任务仅在具有实际证据并满足完成条件时标 DONE；“—”表示尚无该任务证据。

| 任务 ID | 工作项 | 状态 | 最近更新 | 证据/下一步 |
|---|---|---|---|---|
| P0-T01 | 完成四份需求/设计/专项草案及复评 | DONE | 2026-12-08 | 前置提交 ddd990e4 四份完整草案及复评记录 |
| P0-T02 | 登记 Windows 11 强制目标并建立路线图/进度台账 | DONE | 2026-12-08 | e3778477；DEC-15/NFR-01 与两文件；本次迁至 docs 并修正引用 |
| P0-T03 | DF-01 文档基线冻结（仅用户确认） | DONE | 2026-12-08 | 用户明确冻结指令；DF-01-2026-12-08 及四份版本见详细设计 §16.1；本次冻结登记提交 |
| P1-T01 | 盘点 Windows 11 开发环境与工具链 | BLOCKED | 2026-12-08 | 宿主盘点/环境采集脚本完成；缺可执行 Windows 11 渠道，见 §4.1 和首批证据 |
| P1-T02 | 搭建最小 C++20 构建工程与依赖锁定 | IN_PROGRESS | 2026-12-09 | CMake/CTest/core及固定依赖清单保留；重置环境恢复后独立旧版本Debug16/16，当前完整媒体配置17项结果见§1；Win11/固定vcpkg实际构建待补 |
| P1-T03 | 公共类型、错误/Result、时间/ID/资源所有权 | IN_PROGRESS | 2026-12-08 | 公共core及精确时间差各6组单测、独立oracle和ASan/UBSan通过；核心配置3项；待Win11/MSVC同代码验证 |
| P1-T04 | FFmpeg 探测、Unicode 只读路径、解码和帧转换 | IN_PROGRESS | 2026-12-08 | 探测/解码、元数据及[异常输入回归](evidence/2026-12-08-p1-media-robustness.md)在宿主通过；S01～S03完成，S04真实Win11待补；广泛尺寸/性能仍按后续专项验证 |
| P1-T05 | 统一媒体原点、显示帧索引、seek 和 EOF 边界 | IN_PROGRESS | 2026-12-09 | 从已同步原点采用基线55127bc继续；真实EOF完整索引与原生FFV1 Block对应、显式末duration的可信视频排除末边界及EOF ceil查询通过[当前证据](evidence/2026-12-09-p1-video-end.md)。共同原点不升级，完整时间线、更广priming/音视频尾端待补；S04仍IN_PROGRESS，S05 Win11阻塞 |
| P1-T06 | 基础媒体基准与性能遥测 | NOT_STARTED | 2026-12-08 | — |
| P2-T01 | GameProfile schema、模板资产及校验 | NOT_STARTED | 2026-12-08 | — |
| P2-T02 | 源坐标、模板/搜索 ROI、尺度和空间映射 | NOT_STARTED | 2026-12-08 | — |
| P2-T03 | CPU 模板匹配、有效性检查和试匹配服务 | NOT_STARTED | 2026-12-08 | — |
| P2-T04 | 缓存/工作区复用、等价分块与 CPU 微基准 | NOT_STARTED | 2026-12-08 | — |
| P2-T05 | 真实模板及空间适配可行性 | NOT_STARTED | 2026-12-08 | — |
| P3-T01 | 有界匹配流水线、排序与覆盖记录 | NOT_STARTED | 2026-12-08 | — |
| P3-T02 | DENSE 原生逐帧基线 | NOT_STARTED | 2026-12-08 | — |
| P3-T03 | COARSE_TO_FINE 时间抽样和精检窗口 | NOT_STARTED | 2026-12-08 | — |
| P3-T04 | 时序去抖、事件确认、配对、边界及异常 | NOT_STARTED | 2026-12-08 | — |
| P3-T05 | 检测到对局的 headless 集成及专项比较 | NOT_STARTED | 2026-12-08 | — |
| P4-T01 | 导出计划、流策略与能力预检 | NOT_STARTED | 2026-12-08 | — |
| P4-T02 | 快速流复制路径 | NOT_STARTED | 2026-12-08 | — |
| P4-T03 | 精确视频裁剪及编码 | NOT_STARTED | 2026-12-08 | — |
| P4-T04 | 精确音频样本裁剪、重采样及多流同步 | NOT_STARTED | 2026-12-08 | — |
| P4-T05 | 输出事务、独立验证与安全失败 | NOT_STARTED | 2026-12-08 | — |
| P4-T06 | 两种导出集成、兼容性与同质量基准 | NOT_STARTED | 2026-12-08 | — |
| P5-T01 | Win32 应用壳、消息、窗口布局与 DPI | NOT_STARTED | 2026-12-08 | — |
| P5-T02 | 视频预览、播放/暂停/定位与有声播放 | NOT_STARTED | 2026-12-08 | — |
| P5-T03 | 游戏配置 GUI、原始截图/ROI、试匹配 | NOT_STARTED | 2026-12-08 | — |
| P5-T04 | 时间轴、对局复核、编辑与撤销重做 | NOT_STARTED | 2026-12-08 | — |
| P5-T05 | Windows 11 单视频端到端 GUI 与专项 DPI | NOT_STARTED | 2026-12-08 | — |
| P6-T01 | 任务调度器、资源仲裁与模式设置 | NOT_STARTED | 2026-12-08 | — |
| P6-T02 | 工程持久化、迁移、缓存与恢复 | NOT_STARTED | 2026-12-08 | — |
| P6-T03 | 多视频/多游戏批量分析导出与恢复 | NOT_STARTED | 2026-12-08 | — |
| P6-T04 | 长录像、资源压力及 P0 功能回归 | NOT_STARTED | 2026-12-08 | — |
| P7-T01 | CSV/JSON 交换、标注和评估工具 | NOT_STARTED | 2026-12-08 | — |
| P7-T02 | 可选硬件解码、编码与设备选择 | NOT_STARTED | 2026-12-08 | — |
| P7-T03 | 可选 GPU 模板匹配 | NOT_STARTED | 2026-12-08 | — |
| P7-T04 | 真实录像精度与剪辑质量验收 | NOT_STARTED | 2026-12-08 | — |
| P7-T05 | 同质量性能比较及 BALANCED 选择 | NOT_STARTED | 2026-12-08 | — |
| P8-T01 | 可复现 Windows 11 原生发布候选包 | NOT_STARTED | 2026-12-08 | — |
| P8-T02 | 干净 Windows 11 端到端验收与回归 | NOT_STARTED | 2026-12-08 | — |
| P8-T03 | 项目许可证及依赖分发审查 | NOT_STARTED | 2026-12-08 | — |
| P8-T04 | 最终验收报告与发布就绪检查 | NOT_STARTED | 2026-12-08 | — |

### 4.1 首批 P1 子项

子项定义在 ROADMAP §3.2.1；不增加 43 项父任务总数，也不以子项完成率替代软件验收。

| 子项 ID | 状态 | 证据/剩余条件 |
|---|---|---|
| P1-T01-S01 | DONE | 实际宿主/工具链/库缺口已盘点；环境采集脚本与 [首批证据](evidence/2026-12-08-p1-bootstrap.md) |
| P1-T01-S02 | BLOCKED | 未取得可执行 Windows 11 客户端渠道 |
| P1-T02-S01 | DONE | C++20 core/诊断、Debug/Release、两项 CTest；严格警告设置保持 |
| P1-T02-S02 | DONE | 固定 Windows registry/features 保留；可用宿主 FFmpeg/OpenCV 依赖已实际链接和运行，Debug/Release 各 3/3；见 [依赖证据](evidence/2026-12-08-p1-dependencies.md)。Windows pin 的实测归 S03 |
| P1-T02-S03 | BLOCKED | 等待 P1-T01-S02 和 P1-T02-S02 的真实 Win11/依赖证据 |
| P1-T03-S01 | DONE | core 类型/时间/帧元数据/取消/RAII；六组测试、边界及独立 oracle 实际通过 |
| P1-T03-S02 | BLOCKED | 等待 Win11/MSVC；宿主证据不能替代 |
| P1-T04-S01 | DONE | 本地 custom AVIO/基础流盘点/选流、MP4/MKV/中文空格路径/非零 PTS/输入不变/失败取消；Debug/Release 各 4/4，probe 3 组 45 检查 |
| P1-T04-S02 | DONE | 保留首批证据与重新打开记录；精确BGR预算、有限容器截断和坏块头提前EOF均已修复，5组342检查及对应检查点媒体ASan/UBSan通过；[修复证据](evidence/2026-12-08-p1-media-robustness.md) |
| P1-T04-S03 | DONE | 元数据5组396检查，真实异常/unknown-size5组342检查，声明/块头/recurring/资源边界10组9,256检查；对应修复检查点Debug/Release各8/8、媒体ASan/UBSan5/5，当前回归见§1；[元数据](evidence/2026-12-08-p1-media-metadata.md)、[异常证据及覆盖限制](evidence/2026-12-08-p1-media-robustness.md) |
| P1-T04-S04 | BLOCKED | S03宿主增量完成；缺真实Windows11原生运行渠道和固定Windows依赖构建证据 |
| P1-T05-S01 | DONE | 完整差值只舍入一次，core Debug/Release各3/3，新6组858检查；新Fraction oracle各107,333项/0差异、旧72,000项回归、core ASan/UBSan2/2；[证据](evidence/2026-12-08-p1-time-difference.md) |
| P1-T05-S02 | DONE | 全普通A/V与容器起点候选、Provisional/Unknown状态/修订、绑定身份的有预算定长页索引；raw证据/时间异常/相邻半开边界/失败原子性；timeline8组147检查及完整回归通过，[证据](evidence/2026-12-08-p1-media-indexed.md) |
| P1-T05-S03 | DONE | 顺序reader+索引、源快照和逐前缀FrameKey/epoch核对的独立从头重放；CFR/VFR/B帧、重复/负PTS、显式多流、预算/取消/冲突十组755检查；Debug/Release11/11、ASan/UBSan9/9，[证据](evidence/2026-12-08-p1-media-indexed.md) |
| P1-T05-S04 | IN_PROGRESS | 既有定位/起点/Observed参考采用保留；新增唯一普通FFV1/有限Matroska的显式末BlockDuration审计、private最后end提交及FrameKey/EndOfMedia ceil查询。Debug/Release17/17、ASan/UBSan15/15，新增10组346；[视频末边界证据](evidence/2026-12-09-p1-video-end.md)。不证明音频尾端或globalVerified，完整审计及更广容器/编解码器范围待补 |
| P1-T05-S05 | BLOCKED | 缺真实Windows11原生渠道，且S04未完成 |

当前子项为10/16 DONE、5/16 BLOCKED、1/16 IN_PROGRESS；这些工程子项不改变43项稳定父任务和P1～P8的0/40完成统计，也不关闭Windows11平台门禁。

## 5. 人类决策、阻塞和交接

| ID/来源 | 当前需要的条件 | 影响及解除条件 |
|---|---|---|
| DF-01 / P0-T03 | 已确认：2026-12-08 明确冻结四份文档 | DF-01-2026-12-08 已 FROZEN；版本/提交定位见详细设计 §16.1，无需重复确认 |
| P1 开工 | 已确认：同日明确要求开始代码实现 | 实现授权已生效；按冻结基线从 P1-T01 开始，遵守现有需求及质量约束 |
| OP-06 / P1、P5、P8 | 当前只有 Linux 执行能力；需要可执行 Windows 11 客户端/VM | 在 Win11 x64 MSVC 开发终端按 BUILDING 运行环境脚本与原生 presets，保存 JSON/构建/CTest/启动日志；后续再做 GUI 和干净部署。此为执行环境缺口，非重复授权请求 |
| OP-01/02/03/08 | 真实游戏、合法录像、模板与标注/边界及验收约束 | P2-T05/P7-T04/05 等真实子项按 OP 阻塞；合成实现可先推进 |
| OP-04/05 | 切割与同质量/流支持、音视频同步容差 | P4 相应验证前锁定，必要的人类裁决及时提出 |
| OP-07 | 项目许可证和分发材料 | P1 记录构建/依赖，P8 发布前必须关闭 |

这些为当前交接提示，不另建 OP 状态。P1 环境盘点已经启动，工具链/权限/设备以实际探测记录为准；缺失条件只阻塞对应子项，按 ROADMAP §2.2 说明缺口并继续可独立的工程工作。

## 6. 证据及执行记录

初始记录（2026-12-08）：根据用户明确要求更新平台约束和实施/进度文档；基于前置提交 ddd990e4 的候选设计，保留 DEC-01～DEC-14、FR、OP、AT 和 PT 编号，新增 DEC-15，强化现有 NFR-01/AT-N01。尚未产生软件构建或测试证据。

冻结与开工登记（2026-12-08，P0-T03 / P1-T01）：用户明确要求移动 ROADMAP/PROGRESS、冻结四份规范文档并开始代码实现。基于 e3778477 的已有成果，修正 docs 内外链接，登记需求 v0.5、概要设计 v0.5、详细设计 v0.4、性能测试计划 v0.3 及 DF-01-2026-12-08。P0-T03 从 WAITING_USER → DONE，P1-T01 从 NOT_STARTED → IN_PROGRESS。DEC/FR/NFR、OP 和 AT/PT ID 保留；所有软件验收状态未因冻结改变。当前执行主机实际识别为 Linux x86_64，Windows 11 客户端运行证据未取得；后续工程证据按实际结果追加。

首批代码增量（2026-12-08，P1-T01～T03）：冻结提交 [6996d35](https://github.com/ncut-d1z/auto-cut-game-video/commit/6996d352a5bc173a7bf704bdbc8865242772f7da) 已同步 main 并安全 fast-forward 到本地。此增量新增 C++20 工程、公共核心、诊断程序、测试、Win11 环境脚本和固定媒体依赖清单；实际版本为包含本条记录与源码/证据的同一提交。Debug/Release 各 2/2 CTest、core 6/6 组及 196,788 个检查通过。Release 初次构建出现 GCC 优化后的 `maybe-uninitialized` 诊断，已简化测试中 variant 临时对象生命周期，未关闭警告或降低优化，修复后两配置重测通过。ASan/UBSan 在禁用环境不支持的 leak 检测后通过；独立 Fraction oracle 为 72,000 项/0 差异。完整命令、来源、日志摘要和限制见 [首批实现证据](evidence/2026-12-08-p1-bootstrap.md) 与同目录 JSON。未实现媒体读取、检测、GUI、导出；未通过 Win11 或任何完整 AT/PT 门禁。

依赖验证增量（2026-12-08，P1-T02-S02）：用户要求继续并尽早、及时提交推送。基于已同步 [9301003](https://github.com/ncut-d1z/auto-cut-game-video/commit/93010030b8d5c23f121af96e7662ca6a7deb7fad)，补齐 Debian 宿主的匹配开发包，增加固定 18 包清单/校验准备脚本；FFmpeg 与 OpenCV CMake 依赖拆分，smoke 核对编译期和运行期版本并可输出实际构建信息。Debug/Release 各 3/3 CTest 通过，S02 → DONE；父任务保持 IN_PROGRESS，Win11 子项保持 BLOCKED。四份冻结文档未改动。证据与当前改动同提交；媒体探测/顺序解码并行启动，运行验证另记。后续按小增量提交、同步和远端回读核验，不积压未同步成果。

探测增量（2026-12-08，P1-T04-S01）：依赖检查点 [8dfb8ed](https://github.com/ncut-d1z/auto-cut-game-video/commit/8dfb8ed06e2f741ab438bd3c27ccf829fe6be49e) 已推送 main，远端提交/树/17 个改动 blob 均回读一致，本地 fast-forward 完成。随后实现独立只读探测模块、C API 小媒体生成器及三组集成；初次发现显式无效流编号被忽略并修复。最终 Debug/Release 各 4/4 CTest，probe 3/3 组45检查，0失败/跳过；[完整证据](evidence/2026-12-08-p1-media-probe.md)。S01 → DONE，顺序解码及其他 S02～S04 保留，四份冻结文档未改。

顺序解码增量（2026-12-08，P1-T04-S02）：探测检查点 [074138f](https://github.com/ncut-d1z/auto-cut-game-video/commit/074138f3344d8e168254b7b77b8eebf3e89c038a) 已推送main，远端提交/树/22个改动blob回读一致，本地fast-forward完成。新增SequentialVideoReader、真实EOF/错误终态、独立不可变帧、原始PTS及有预算BGR8转换。审查并修复容器SAR遗漏、已知不支持色彩静默接受、色度位置被快捷路径忽略、缺PTS重置已知时间等问题；真实夹具覆盖前三类，异常PTS分支保留后续采证。最终Debug/Release各5/5，probe3组45检查、decode9组640检查；媒体ASan/UBSan2/2，0失败/跳过，leak检测关闭。14个编译输入全程未变，四份冻结文档未改；详见[解码证据](evidence/2026-12-08-p1-media-decode.md)。S02 → DONE，父任务仍待S03/S04，未改变任何完整AT/OP状态。

元数据增量（2026-12-08，P1-T04-S03）：顺序解码检查点 [0c7a3e6](https://github.com/ncut-d1z/auto-cut-game-video/commit/0c7a3e6517707ffc7fbbafbb2c1fc074830a47e2) 已在开始时核对本地与远端一致。新增原始容器/流标签、codec/pixel/color、声道布局及未知状态、显示矩阵、文件身份/时间及有预算复制；六流MKV、PNG封面MP4及旋转夹具完成。最终Debug/Release各6/6，metadata5组396检查，0失败/跳过；10个编译输入全程未变。并行异常实验发现精确BGR预算误拒、截断和等长坏Block头可能提前EOF，S02从DONE重新打开为IN_PROGRESS，S03仍IN_PROGRESS；失败不被本次元数据通过掩盖。四份冻结文档未改，完整AT/OP状态不变；详见[元数据证据](evidence/2026-12-08-p1-media-metadata.md)。

异常输入修复增量（2026-12-08，P1-T04-S02/S03）：元数据检查点 [4b30479](https://github.com/ncut-d1z/auto-cut-game-video/commit/4b304793eeba93bcca314b6ca5db72e0c6f89ef6) 已推送main，远端提交/树/21个改动blob回读一致并完成本地fast-forward。移除错误的BGR预算→解码器内部像素上限关联；加入只读有界容器声明/块头检查，保留unknown-size及未检查载荷/CRC的诊断。原四组实际失败变绿，新增合法unknown-size正例；独立审查又发现相同重复Tracks误拒，按RFC纠正生产代码及原错误测试期望，保留红→绿日志。最终Debug/Release各8/8、五项媒体ASan/UBSan5/5；robustness5组342检查，container_bounds10组9,256检查，23个编译输入全程未变。S02恢复DONE、S03→DONE；四份冻结文档未改、S04仍BLOCKED、完整AT/OP不变；详见[修复证据](evidence/2026-12-08-p1-media-robustness.md)。本增量与证据同提交，继续及时同步和回读。

精确时间差增量（2026-12-08，P1-T05-S01）：从本地/远端一致且工作区干净的 [926ffa0](https://github.com/ncut-d1z/auto-cut-game-video/commit/926ffa086cafa4c54a91e039a4bad1dd25edbb94) 继续。新增标准整数宽中间量的subtractTimestamps，先精确相减再单次舍入；跨时基极值抵消不假溢出。core Debug/Release各3/3，新单测6组858检查，旧core6组196,788检查；独立Fraction新107,333项及旧72,000项均在两配置0差异，core ASan/UBSan2/2。17个最终输入未变，四份冻结文档未改；[证据](evidence/2026-12-08-p1-time-difference.md)。S01→DONE，S02开始集成；本检查点不声称新版本完整媒体验证，随后单独记录。

共同原点、索引与重放增量（2026-12-08，P1-T05-S02/S03）：精确时间差检查点 [460c139](https://github.com/ncut-d1z/auto-cut-game-video/commit/460c13903d7ff5d0dd4915792ca111eb2404be1a) 已推送main，远端提交/树/27个改动blob回读一致，本地fast-forward完成。新增只产生Provisional/Unknown的共同原点、严格revision修订、固定页元数据索引与独立从头重放；索引不持像素，失败不提交记录或前帧边界，页面迭代释放，常量页定位hint支持顺序查询。重放逐帧核对原始key/format epoch，前后验证源快照；错误/EOF释放顺序解码资源，已接受前缀仍可查询。零索引容量保留统一语义：可建立空索引，首次append返回ResourceExhausted且无接受；真实测试原预期保持。

该增量最终Debug/Release各11/11、ASan/UBSan9/9（core2+media7）通过，九条configure/build/ctest退出码均为0；47份源码/构建输入前后SHA256一致。timeline8组147检查，indexed reader10组755检查；真实媒体覆盖重复与负PTS，当前封装器补写missing并拒绝reversed，后二者只记纯元数据测试，不虚报真实覆盖。LeakSanitizer未验证，第三方共享库未重新插桩。S02/S03→DONE，父P1-T05保持IN_PROGRESS，S04未实现、S05阻塞；四份冻结规范及完整AT/OP状态不变。实现版本为包含本条记录、源码和[证据](evidence/2026-12-08-p1-media-indexed.md)/[机器记录](evidence/2026-12-08-p1-media-indexed.json)的同一提交，原始日志在`artifacts/validation/media-indexed/`。

精确查找与独立定位首批增量（2026-12-08，P1-T05-S04）：从本地/远端已核对且工作区干净的索引检查点 [5a476cb](https://github.com/ncut-d1z/auto-cut-game-video/commit/5a476cb84ab97dbe7a402064212365e2bc9c6997) 继续。新增 `frameAtOrAfter`，只对Complete、无全序列时间异常的非空索引精确比较原始有理数时间；早于首帧按ceil语义返回首帧，晚于最后帧起点返回TimestampUnreliable，不应用暂定O或根据duration/FPS制造EOF时间。每帧索引加入固定大小的SHA-256像素/格式证明和前序关键帧候选位置，证明与候选链随原有append事务提交；digest按1MiB块检查取消。

`locateFrame` 为满足可靠原始PTS、单一format epoch和全记录证明的完整索引建立独立会话，seek/flush后严格匹配完整raw key、epoch及像素/格式证明，成功后才赋全局displayIndex；候选不可信、局部预算耗尽或seek/对齐失败会关闭该会话并重新从头回放。旧 `replayFrame` 也校验证明，取消和源冲突保持错误。原顺序会话不改变，未实现最终有状态预览游标；成功BGR帧计数排除探测内部工作和失败转换，不作为端到端加速结论。

本首批最终Debug/Release各13/13、ASan/UBSan11/11（core2+media9）通过，九条configure/build/ctest命令全部exit0；51份源码/构建输入前后SHA256一致。frame locator8组181检查、locate7组391检查三配置一致；FFV1 CFR/VFR各6次非零候选局部定位，MPEG4 B帧5次局部/1次从头回放。原有11项检查在完整配置回归；LeakSanitizer未验证，宿主第三方共享库未重新插桩。S04从NOT_STARTED→IN_PROGRESS，子项10 DONE/5 BLOCKED/1 IN_PROGRESS；可信O/最终时间及真实missing/reversed、音视频首样本/priming/延迟/尾端属于后续增量，不提前纳入本次覆盖。四份冻结规范及43项父任务口径不变，完整AT/OP状态不变。实现版本为包含本条记录、源码和[定位证据](evidence/2026-12-08-p1-media-locate.md)/[机器记录](evidence/2026-12-08-p1-media-locate.json)的同一提交，原始日志在`artifacts/validation/media-locate/final/`。

真实时间异常与有限起点证据增量（2026-12-08，P1-T05-S04）：从已同步定位检查点 [dada001](https://github.com/ncut-d1z/auto-cut-game-video/commit/dada00188edb7ac80f9e2cc1b01f8c75d0e53a6e) 继续。通过完整FFV1编码载荷构建合法Matroska缺失/逆序PTS夹具，独立解复用/CPU解码核对原始与best-effort PTS、所有像素及源字节不变。生产索引保留六帧和真实异常，异常处及其前帧不补可靠半开末边界，时间查询拒绝不可靠映射，按全局FrameKey从头回放并验证像素证明；不依靠破坏编码载荷制造异常。

新增 `collectStartEvidence`，为全部普通A/V流分别有限预读并复核同一源快照；选流不缩小候选集合。当前仅验证FFV1/MPEG4视频与受限Matroska PCM_S16LE。手工skip保留raw PTS和样本offset，完整丢弃帧后继续扫描，只有真demux/decoder EOF才可标EmptyAtEof。真实17sample及纳秒时基样本验证精确相加；审查修复了native-frame预算误用BGR预算、未约简具体时间操作数导致精确纳秒结果被误拒，以及laced Block级padding被FFmpeg重复附到每个包后的误丢/假空风险。带padding且无法证明独立Block、未知位置、跨帧skip或未验证initial padding保持Unknown；不支持的编解码器/MOV音频保持Unsupported。包/字节/帧预算只计显式循环，native-frame限制在receive后检查，不冒充全部探测I/O、内部内存或RSS上限。共同候选不更新O/revision/index，也不证明全局最早时间或可信最终边界。

本增量最终Debug/Release各14/14、ASan/UBSan12/12（core2+media10）通过，九条configure/build/ctest命令全部exit0；59份源码/构建输入前后SHA256一致。locate9组491、start evidence12组1,156、frame locator8组181检查在三配置一致通过；原有检查完整回归。LeakSanitizer关闭未验证，宿主第三方共享库未重新插桩；Windows11未运行。S04维持IN_PROGRESS，子项10 DONE/5 BLOCKED/1 IN_PROGRESS、43项稳定父任务及P1～P8的0/40口径不变；四份冻结规范及完整AT/OP状态不变。实现版本为包含本条记录、源码和[起点证据](evidence/2026-12-08-p1-media-start-evidence.md)/[机器记录](evidence/2026-12-08-p1-media-start-evidence.json)的同一提交，原始日志在`artifacts/validation/start-evidence/final/`。

原生时间资格与首呈现参考采用增量（2026-12-08，P1-T05-S04）：从本地/远端已核对且工作区干净的起点证据检查点 [f81839b](https://github.com/ncut-d1z/auto-cut-game-video/commit/f81839be556c1f513fba37f0702f2357ab600cfd) 继续。新增不可从公开DTO构造的 `CollectedStartEvidence`，由 `collectStartEvidenceSnapshot` 调用真实collector再检查原生Matroska时间资格；复制/移动共享只读记录，展示副本的修改不影响事实。旧 `collectStartEvidence` 继续保留FFmpeg解码观察的诊断用途，未追溯改写其已有17sample/纳秒时基证据含义。

原生扫描按真实TrackNumber绑定PCM样本率，要求本轮支持的有限声明、默认轨道时钟、零原始CodecDelay/TrackOffset/SeekPreRoll、整样本DiscardPadding及可完整表示的uint32 skip范围。真实CodecDelay 1ns/10000ns、±1ns padding和±354167ns的17样本舍入均在新采用入口保持Unknown；±375000ns对应18samples的毫秒/纳秒时基正例通过。审查补上整样本数超过uint32时被截断成零的防护，±268435456000000ns明确作为padding超过Block的结构压力输入；另区分绝对负播放语义与采用O后的合法负相对时间。未知大小、未知语义和预算耗尽清除资格；非Matroska采用暂Unsupported。固定上限为1,048,576次头检查、64MiB实际读取、4,096条轨道，借用FILE位置在各退出路径恢复；不认证载荷/CRC或总I/O/RSS。

`revisedFromDecodedStarts` 核对同源/当前revision、完整native binding与全普通A/V集合，逐流重算首呈现候选，成功只生成严格新revision的 `ObservedFirstPresentation` / `DecodedFirstPresentations` 原点。`reopenWithDecodedOrigin` 创建新reader和全新空索引，生成新revision的key并拒绝旧key；旧对象成功/失败均不变，调用方显式替换当前owner，历史对象不被全局撤销。真实后续900ms帧早于采用的1000ms参考时，−100ms相对时间、逆序告警与时间映射拒绝均保留；本状态不证明全局最小值、完整时间线或可信尾端，正常EOF不制造最后一帧排除末时间。

本增量最终Debug/Release各16/16、ASan/UBSan14/14（core2+media12，bootstrap/smoke关闭）通过，九条configure/build/ctest命令全部exit0；65份源码/构建输入前后SHA256一致。origin adoption8组86、timing policy8组276、旧start evidence12组1,156及locate9组491检查均在三配置通过，其他既有测试回归。初次新增测试的FILE deleter属性警告和MP4/YUV420夹具尺寸配置错误已在测试侧修正，未关闭严格警告或降低正式门槛，最终矩阵重新验证。LeakSanitizer关闭未验证，第三方共享库未重新插桩；没有Win11运行证据。S04仍IN_PROGRESS，16子项10 DONE/5 BLOCKED/1 IN_PROGRESS、43父任务及P1～P8的0/40口径不变；四份冻结规范及完整AT/OP状态不变。实现版本为包含本条记录、源码和[原点采用证据](evidence/2026-12-08-p1-origin-adoption.md)/[机器记录](evidence/2026-12-08-p1-origin-adoption.json)的同一提交，原始日志在`artifacts/validation/decoded-origin/final/`。

视频末边界增量（2026-12-09，P1-T05-S04）：从远端已核对的 [55127bc](https://github.com/ncut-d1z/auto-cut-game-video/commit/55127bc4ffcc483643d6635f521c13728c1b1707) 恢复重置后的临时工作目录。固定18个宿主依赖包大小/SHA通过，独立旧版本源码快照Debug 16/16通过；CMake4.5.1、GCC14.2及媒体库版本延续，本轮Ninja实际为1.13.0.git.kitware.jobserver-pipe-1，区别于此前1.13.2。环境恢复不冒充新实现验证。

新增显式 `verifyEndOfMedia`：真实demux EOF与decoder drain、Complete非空索引、可靠严格有序original PTS、单format epoch及全部replay proof为前提；新只读InputSession复核同源/revision、native snapshot及inventory。唯一普通FFV1视频的有限Matroska原生Block必须unlaced、无引用依赖且clock合格，其序号/数量/精确起点逐条与解码索引对应。末Block显式正duration及sum须受范围检查，早先显式duration跨下一起点则拒绝；DefaultDuration、Info.Duration、FPS及FFmpeg duration hints不作为尾证据。成功私有事务补写最后record.endExclusive和带原始TrackNumber/位置的证据；分配与所有源/取消检查在提交前，失败保持已有历史元数据。

`boundaryAtOrAfter` 以raw时间做精确ceil，返回真实FrameKey或EndOfMedia；等于lastStart仍是最后帧，(lastStart,verifiedEnd]映射EOF，超尾返回InvalidArgument，不静默裁剪；未知尾仍TimestampUnreliable。旧frameAtOrAfter维持仅帧查询。公开DTO副本不能安装证据，消费时仍须复核snapshot/revision；新revision需重新完整解码与审计。共同原点/revision不因末边界审计升级，音频尾端未证明。

真实末帧1200ms+显式75ms确认1275ms，与40ms提示推测1240ms区分；缺失/零显式duration时FFmpeg实际仍给40ms，生产保持未知。纳秒精确值、lacing115ticks被分成57/58、uint64最大duration映射int64最大、早先duration重叠、倒序/绝对负值和Timestamp后置导致实际全0PTS的推荐顺序偏离压力例均有记录。独立fixture Debug/Release各16实际输入、96帧、1,004项检查、917,280像素字节，另有21项native结构探针；这些与生产检查数量分列。初次target构建只因新测试range-loop-construct警告失败，const auto&修正后targeted十组346通过，未关闭Werror，也不记成旧生产源码红绿对比。

本增量最终Debug/Release各17/17、ASan/UBSan15/15（core2+media13，bootstrap/smoke关闭）通过，九条configure/build/ctest命令全exit0；69份源码/构建输入前后SHA256一致。末边界10组346及所有既有测试在三配置回归。LeakSanitizer关闭未验证，第三方共享库未重新插桩，无Win11运行证据；S04仍IN_PROGRESS，16子项10 DONE/5 BLOCKED/1 IN_PROGRESS、43父/P1～P8的0/40口径不变。四份冻结规范及完整AT/OP状态不变。实现版本为包含本条记录、源码和[视频末边界证据](evidence/2026-12-09-p1-video-end.md)/[机器记录](evidence/2026-12-09-p1-video-end.json)的同一提交，原始最终日志在`artifacts/validation/video-end/final/`。

后续每次会话/任务追加一条实际记录（以下为空模板，不是已执行结果）：

| 字段 | 记录内容 |
|---|---|
| 日期/任务 ID | 实际日期、任务与子项 |
| 开始/结束状态 | 如 NOT_STARTED → IN_PROGRESS → DONE，或 BLOCKED |
| 基准/实现版本 | 分支、开始 HEAD、实现提交或同提交说明、远端同步核验 |
| 环境与输入 | 真实 OS/构建号/架构、工具链/依赖、配置/夹具/哈希；GPU 不可测需注明 |
| 命令与结果 | 实际构建/测试命令、退出码、通过/失败/跳过数、证据路径 |
| 关联 AT/PT | 实际执行子项及结果引用；AT 全项仍按需求 §12 |
| 变更/限制 | 修改文件、未验证项、已知问题、与设计差异、是否需用户决策 |
| 下一步 | 首个可执行任务、阻塞解除条件及并行可做工作 |

## 7. 本轮交接结论

P0文档冻结/迁移已完成；P1-T04宿主探测、受限CPU顺序解码、元数据及损坏输入回归保留。P1-T05已有精确时间差、索引、独立定位、真实时间异常、首样本诊断和Observed参考采用；本次补上受限原生FFV1视频末边界审计及带EOF标签的精确ceil查询。已同步基线为55127bc，本视频末边界检查点由当前Git及同提交证据定位；后续仍逐增量及时同步并回读。

下一步继续P1-T05-S04：补完整时间线审计及更广容器/编解码器的原生时间、priming、CodecDelay和音视频尾端证据。有状态预览游标与长录像成本仍需独立实现/测量。元数据入口保持Provisional/Unknown，ObservedFirstPresentation只表示采用首呈现参考；新视频尾端证据也不授予globalVerified、音频尾端或导出资格。普通Complete EOF、公开DTO及duration/FPS提示不能绕过显式审计。raw Timestamp与O保持精度，从头回放仍为定位基准；当前owner安装新revision后须重建索引并重新审计尾端。

无需重做冻结或再次询问开工。Windows11原生/固定vcpkg、长录像打开/索引/定位成本及广泛格式/尺寸仍需实际证据；工程子项为10/16 DONE、5/16 BLOCKED、1/16 IN_PROGRESS，P1～P8父任务仍为0/40，不代表完整剪辑软件已完成。

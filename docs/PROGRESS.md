# 项目开发进度

- 项目：auto-cut-game-video
- 文档版本：v0.28
- 初始化日期：2026-12-08
- 最近更新：2026-12-15（Asia/Singapore）
- 任务定义：[ROADMAP.md](ROADMAP.md)
- 验收权威入口：[需求 §12](REQUIREMENTS.md)；开放项权威入口：同文件 §11；详细设计导航：[DETAILED_DESIGN.md](DETAILED_DESIGN.md) §15.1
- 说明：本文件为唯一实施任务状态及交接台账，不复写 AT 的通过条件或 OP 状态；路线图任务数量不代表代码量或工时。每次任务变更及时更新日期、表格、证据与交接。

## 1. 当前快照

- 当前阶段：P0 完成。P1 宿主工程保持已验证状态，P2-T01 的配置与资产、P2-T02 的几何与采样、P2-T03 的 CPU 匹配及试用服务各完成两个宿主子项。Windows 11 验证条件仍缺。
- 授权及基线：用户于 2026-12-08（Asia/Singapore）明确要求将 ROADMAP/PROGRESS 移至 docs、冻结四份文档并开始代码实现；DF-01-2026-12-08 为冻结基线（详见详细设计 §16.1）。冻结前 HEAD：[e3778477](https://github.com/ncut-d1z/auto-cut-game-video/commit/e3778477e12701595101ac14fc5eef7185717848)。首次冻结记录与本次文档迁移在同一提交，不填尚不存在的自指 SHA。
- 当前实现：真实配置与 PNG 快照、源显示坐标与区域映射、逐阶段候选规划、真实帧全图采样与候选框回映、[CPU 多尺度匹配](evidence/2026-12-15-p2-cpu.md)和[多模板及试匹配](evidence/2026-12-15-p2-trial.md)。详见[几何与采样验证](evidence/2026-12-15-p2-sampling.md)及[配置与资产验证](evidence/2026-12-09-p2-profile.md)。
- P1～P8 实现/验证完成：0/40（0% 按任务数量）；P0 文档/过程完成 3/3。开始实施不等于任一软件任务完成或 AT 通过。
- 实际验证宿主：Debian13 x86_64、GCC14.2.0、CMake4.5.1、Ninja1.13.0.git.kitware.jobserver-pipe-1、FFmpeg 7.1.5 开发包 + 7.1.6 运行库（五库 API 一致）/ OpenCV 4.10。当前基准实际CPU基数为9个系统在线逻辑处理器，RAM口径及缺测见证据；不把系统值当容器配额。既有18个固定宿主包恢复记录保留。未取得Windows11/MSVC/SDK/PowerShell或Windows vcpkg pin运行证据，不能替代平台验收。
- 当前检查点及下一步：固定 6628be6，Debug、Release、ASan/UBSan 各 28/28，112 份输入一致。P2-T03-S02 → DONE。下一项独立宿主工程为 P2-T04 的工作区复用和分块等价性验证。
- 原始真实录像/模板：尚未指定，OP-01/02/03/08 保留；不阻止 P1/P2 合成工程工作。其他开放项见需求 §11。
- P2-T01 历史测试：Debug/Release各24/24、ASan/UBSan22/22，0失败/跳过；九条产品configure/build/ctest均exit0，三配置clean-at-configure，98份C++/CMake输入前后相同。新增JSON7组含256次混合树round-trip、asset10组1143、profile12组1083检查在三配置通过，既有core/media/diagnostics/benchmark全回归。[原始矩阵](evidence/p2-profile-final-builds.json)如实保留辅助runner在测试成功后的后处理错误及修正，未更改源码或重跑结果。历史P1基准21/21、21/21、19/19与五尺寸矩阵保留；LSan关闭、外部库未插桩、Win11未测，完整AT状态不变。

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
| P1 | 6 | 0 | IN_PROGRESS | 18个工程子项为12 DONE、6 BLOCKED、0 IN_PROGRESS；宿主P1-T06-S01完成，真实Win11独立待补 |
| P2 | 5 | 0 | IN_PROGRESS | P2-T01～T03 共 6 个宿主子项 DONE、3 个 Win11 子项 BLOCKED |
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
| P1-T02 | 搭建最小 C++20 构建工程与依赖锁定 | IN_PROGRESS | 2026-12-09 | 工程及固定依赖保留；开启benchmark的Debug/Release21/21、ASan/UBSan19/19，当前证据见§1；Win11/固定vcpkg实际构建待补 |
| P1-T03 | 公共类型、错误/Result、时间/ID/资源所有权 | IN_PROGRESS | 2026-12-08 | 公共core及精确时间差各6组单测、独立oracle和ASan/UBSan通过；核心配置3项；待Win11/MSVC同代码验证 |
| P1-T04 | FFmpeg 探测、Unicode 只读路径、解码和帧转换 | IN_PROGRESS | 2026-12-08 | 探测/解码、元数据及[异常输入回归](evidence/2026-12-08-p1-media-robustness.md)在宿主通过；S01～S03完成，S04真实Win11待补；广泛尺寸/性能仍按后续专项验证 |
| P1-T05 | 统一媒体原点、显示帧索引、seek 和 EOF 边界 | IN_PROGRESS | 2026-12-09 | 从已同步视频末边界基线67437c4继续；受限全普通A/V完整审计、VerifiedPresentationMinimum严格revision采用、PCM有效区间/最大末时刻通过[当前证据](evidence/2026-12-09-p1-timeline-evidence.md)，既有定位/异常/视频尾端回归。S01～S04宿主工程完成，S05真实Win11阻塞；更广codec语义保留后续兼容/导出范围 |
| P1-T06 | 基础媒体基准与性能遥测 | IN_PROGRESS | 2026-12-09 | 实现4bb57dd；S01宿主基准/遥测、五尺寸Release重复及原始证据完成，S02真实Win11仍BLOCKED；[证据](evidence/2026-12-09-p1-probe-decode.md) |
| P2-T01 | GameProfile schema、模板资产及校验 | IN_PROGRESS | 2026-12-09 | 固定a2ac6b1：S01/S02宿主工程DONE，三配置24/24、24/24、22/22；S03真实Win11仍BLOCKED；[证据](evidence/2026-12-09-p2-profile.md) |
| P2-T02 | 源坐标、模板/搜索 ROI、尺度和空间映射 | IN_PROGRESS | 2026-12-15 | 固定 c874a6d 宿主三配置各 26/26，S01/S02 完成，S03 缺真实 Win11。[证据](evidence/2026-12-15-p2-sampling.md) |
| P2-T03 | CPU 模板匹配、有效性检查和试匹配服务 | IN_PROGRESS | 2026-12-15 | 固定 6628be6 宿主三配置各 28/28，S01/S02 完成，S03 缺真实 Win11。[匹配](evidence/2026-12-15-p2-cpu.md)与[试用](evidence/2026-12-15-p2-trial.md) |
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
| P1-T05-S04 | DONE | 支持范围内的全普通A/V完整呈现minimum及严格revision、精确PCM有效边界/最大末时刻，结合既有显式视频末边界、真实重复/缺失/逆序与delay反例、可验证局部seek/从头回放，完成本宿主证据合同；未知范围明确限制。Debug/Release18/18、ASan/UBSan16/16，新增timeline evidence10组346，[完整呈现审计证据](evidence/2026-12-09-p1-timeline-evidence.md)及[视频末边界证据](evidence/2026-12-09-p1-video-end.md)。不授予单调时间线、全部codec或导出资格 |
| P1-T05-S05 | BLOCKED | S04宿主工程完成；仍缺真实Windows11原生渠道及P1-T04-S04平台证据 |
| P1-T06-S01 | DONE | 固定4bb57dd完成Debug/Release21/21、ASan/UBSan19/19，88源码输入不变；R02/R05/R07/R10/R14各1预热+5测量、360真实帧和229资源样本，65原始结果，独立11,590检查；[完整证据](evidence/2026-12-09-p1-probe-decode.md) |
| P1-T06-S02 | BLOCKED | 依赖S01及P1-T05-S05；缺真实Windows11原生运行渠道，宿主结果不能替代 |

当前子项为12/18 DONE、6/18 BLOCKED、0/18 IN_PROGRESS；P1-T06两个稳定子项按ROADMAP §3.2.1定义。这些工程子项不改变43项稳定父任务和P1～P8的0/40完成统计，也不关闭Windows11平台门禁。

### 4.2 P2-T01 子项

| 子项 | 状态 | 证据/下一步 |
|---|---|---|
| P2-T01-S01 | DONE | 固定a2ac6b1严格JSON/schema、精确来源、缺省及未知扩展、canonical hash与revision/copy值语义，三配置全回归；JSON7组/256混合树，profile12组1083；[证据](evidence/2026-12-09-p2-profile.md) |
| P2-T01-S02 | DONE | S01满足；实际PNG/安全路径/hash/逐引用尺寸、精确IDAT展开、预算/取消、规范化不可变快照及复制隔离；asset10组1143与profile集成在三配置通过，支持范围和后续匹配资格明确 |
| P2-T01-S03 | BLOCKED | 缺真实Windows11/MSVC/SDK/PowerShell渠道；当前宿主运行不替代目标平台证据 |

P2-T01 独立统计为 2/3 DONE、1/3 BLOCKED。

### 4.3 P2-T02 子项

| 子项 | 状态 | 证据/下一步 |
|---|---|---|
| P2-T02-S01 | DONE | 真实配置、四种搜索组合、有效区域、仿射逆映射、退化输入与 R01～R18 坐标真值在三配置通过，含夹具 729 项检查 |
| P2-T02-S02 | DONE | 已满足 S01，FFV1、PNG 与 FrameKey 集成。三阶段输入、像素、源框和负向验证各 620,078 项检查，含夹具。三配置各 26/26 |
| P2-T02-S03 | BLOCKED | 真实 Windows 11 / MSVC / vcpkg / DPI 运行渠道尚不可用 |

P2-T02 独立统计为 2/3 DONE、1/3 BLOCKED。见[完整宿主结果](evidence/2026-12-15-p2-sampling.md)，此前的[隔离测试](evidence/2026-12-13-p2-geometry.md)仅作历史记录。

### 4.4 P2-T03 子项

| 子项 | 状态 | 证据/下一步 |
|---|---|---|
| P2-T03-S01 | DONE | 三种方法及单模板多尺度 CPU 入口三配置各 27/27。13 组双精度对照的最大绝对误差 2.16676×10⁻⁸ |
| P2-T03-S02 | DONE | 多模板、单帧与短区间三配置各 28/28。每次 vision.trial 含夹具 178 项检查，12 条正式与试用结果逐项核对 |
| P2-T03-S03 | BLOCKED | 缺真实 Windows 11 / MSVC / vcpkg 环境及 P2-T02-S03 平台证据 |

P2-T03 独立统计为 2/3 DONE、1/3 BLOCKED。见[多模板及试用结果](evidence/2026-12-15-p2-trial.md)。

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

P2-T03-S02 宿主验证（2026-12-15）。固定已推送并回读的 6628be6，Debug、Release、ASan/UBSan 三次增量配置、构建和 CTest 共九条命令退出 0，各 28/28，0 跳过。112 份 C++/CMake 输入清单与 Git 一致。12 条多模板证据逐条核对，单帧试用只改动本次命中判断。3 个配置的 13 次 double 对照均保持最大绝对误差 2.16676×10⁻⁸。原生 Win11、GUI、真实识别准确率、性能和完整验收待补。见[复现及结果](evidence/2026-12-15-p2-trial.md)。

P2-T03-S02 多模板调用（2026-12-15）。草稿快照 8fcd567 已推送并回读。新增 matchFrame 与 matchTrial，按配置顺序逐个执行同一 CPU 路径。每个结果保留原始模板索引与成功或错误证据，取消和无效帧中止整次调用。用 FFV1、真实 PNG 和三个非等间隔时刻逐项比对正式及试用结果，检查同帧 START/END 命中、独立阈值、禁用、越界、低纹理、预算、取消、时间线和修改隔离。portable-dev-media-debug 构建和全量 CTest 退出 0，28/28，vision.trial 含夹具 178 项检查。后续固定提交复验。

P2-T03-S02 草稿快照（2026-12-15）。在已回读的 d5fafc1 上新增试匹配快照。单个启用 START 或 END 即可试用，自动入口保持双类别和原有像素有效性要求。两种用途均验证结构、预算、禁用资产及取消，检测结果标记用途。常量 CCOEFF 在试用时返回低纹理警告与 InvalidCandidate。portable-dev-media-debug 全量构建与 CTest 退出 0，27/27，通过后再接入整帧调用。见[配置语义](PROFILE_SCHEMA.md)。

P2-T03-S01 宿主验证（2026-12-15）。固定已推送并回读的 1b9b61d，三个干净工作树配置均增量构建，九条命令退出 0，各 27/27，0 跳过。109 份输入的 Git、实测和 CMake 清单一致。每次 vision.matcher 含夹具 298 项检查，满足 aa6a157 预登记口径。见[匹配验证](evidence/2026-12-15-p2-cpu.md)。S02 按同一算法实现短区间和单帧试用，原生环境仍待补。

P2-T03-S01 实现检查点（2026-12-15）。预登记 aa6a157 已推送并回读。新增 OpenCvTemplateMatcher 的 CPU 单模板多尺度路径。两端使用相同 BGR 或灰度，按方法检查模板和各窗口的分母，独立记录退化模板、无效窗口及非法响应，按有效得分判定并保留源框、分析框、阈值及尺度。首轮 `vision.matcher` 退出 8，共用常量 PNG 的 END 模板仍配置 CCOEFF，freezeProfile 正确拒绝。保留拒绝断言，改用两份 SQDIFF 定义验证精确同分。严格 Debug 构建和完整 CTest 退出 0，27/27（9.68 s）。匹配 298 项检查，13 个独立双精度最优值对照，最大绝对误差 2.16676×10⁻⁸。109 项 CMake 输入清单 SHA-256 为 `7228e9c9be8f099bbb139408d18be04191c3afcebffc3953df295957006a6d5a`。S01 待固定实现版三配置复核。S02、S03 及完整 AT 尚未完成。

P2-T03 开工（2026-12-15）。本地与远端 main 一致为 2a190f8，P2-T02-S02 已有真实配置、像素和帧身份的宿主三配置回归。复用同一 Debian 13、GCC 14.2、OpenCV 4.10 环境。实现和测试之前已在 ROADMAP §3.3.3 登记 double 对照误差、响应有效范围、退化检查、警告与精确判决规则。S01 验证前不记录通过或真实模板适用性结论。

P2-T02 宿主验证（2026-12-15）。4704d01、9fb84d2、c874a6d 已分别推送 main 并核对远端提交、父提交、树和本地快进。固定 c874a6d，三次干净配置，九条命令退出 0。Debug、Release、ASan/UBSan 均为 26/26，0 失败、0 跳过。105 份构建输入与 Git、前后清单、CMake 清单完全相同。按 ROADMAP §4 澄清 §3.3.2 的循环依赖，S01、S02 按子项表记录宿主结果，S03 保留原生条件。父任务、全部平台门禁和 AT/OP 均未关闭。[复现及失败记录](evidence/2026-12-15-p2-sampling.md)和[机器结果](evidence/2026-12-15-p2-sampling.json)保留证据及局限。

P2-T02 源帧与栅格集成（2026-12-15）。从已推送并回读的 9fb84d2 继续。新增 prepareAnalysisInput，保留源 FrameKey、formatEpoch、快照和候选索引，使用完整 BGR8 栅格，按需从原 PNG 生成单个候选，支持预算预检、取消、步长校验和局部坐标回映。65×49 非等间隔 FFV1、非方形 SAR 和真实 PNG 在 Debug 首次 26/26。追加 R10 与 R14 后 25/26，vision.sampling 失败。独立复现 1001×777→500×388 的 582,000 个分量中有 1 个越过半级误差界，(89,74) 通道 2 的精确积分为 63388822/777777，OpenCV 4.10 INTER_AREA 给出 82。改用整数重叠面积累加、末步就近取整（正半向上），同例得到 81。放大使用 INTER_LINEAR。未放宽原测试或改变原生默认值。R10 的 3840×2160→1280×720 与独立逐块 3×3 均值完全相符。Debug 严格构建与全量 CTest 退出 0，26/26（7.86 s），geometry 729、sampling 620,078 项检查（含夹具）。105 项输入清单 SHA-256 为 `a53443368619181cb9573384ca7dddfa2c9f3c2a9892f4173e77a60bf63b7bee`。仅验证合成几何与采样，未执行 P2-T03 响应计算、真实游戏或 Win11 验收。

P2-T02 边界复核（2026-12-15）。从已推送并回读的 4704d01 继续。在真实类型上新增 18 种尺寸 × 3 阶段的坐标验证，用整数交叉乘积检查正反向最小包围框、边缘单像素、上下限和比例。仅测栅格数学，不宣称 8K 解码、匹配或导出通过。Debug 的 `ctest --preset portable-dev-media-debug -R '^vision.geometry$' --verbose` 初次退出 8，复现五项失败。零宽/零高的小数拖动产生像素、未知阶段被视为 refine、归一化锚点 0.1×100 经扩展精度上取整得到 11、3×3 源 ROI 在 1/4 降采样后错误接受 4×3 模板。修复前置检查、统一 binary64 坐标乘积并检查源和分析两个栅格的尺寸。补充非法枚举、单尺度及预算检查。严格 Debug 全量构建、CTest（命令同下）均退出 0，25/25（4.53 s），vision.geometry 含夹具 729 项检查。102 项构建输入清单 SHA-256 为 `98bb33f8afcb31a484532f57977a03e188e73c26ccb9549e05b7d1ba00041607`。

P2-T02 真实配置回归（2026-12-15）。从本地与远端一致的 d15e4bd 开始。两份依赖脚本成功，18 包及 JSON 3.12.0 头文件/许可哈希通过。Debian 13 的 FFmpeg 运行库为 7.1.6，五库 API 与固定开发包匹配。使用 portable-dev-media-debug、OpenCV_DIR 指向已准备的前缀、ACGV_BUILD_BENCHMARK=ON。CMake 配置成功，首次构建 acgv_vision_geometry_tests 退出 1。原测试在第 17 行尝试默认构造 GameProfile、TemplateDefinition，真实 StableId 禁止空 ID，历史隔离验证未涵盖这一点。抽出既有 PNG 和 schema 夹具，改从 parseGameProfile 获得真实类型，按运行期 check/take/expectError 进行验证。未改生产 ID、校验或编译选项。

修复后执行 `cmake --build --preset portable-dev-media-debug --parallel 5`、`ctest --preset portable-dev-media-debug --verbose` 均退出 0。完整 25/25（4.29 s），vision.geometry 含夹具共 64 个检查，profile.contracts 仍为 12 组 1,083 个检查。构建清单 102 项，SHA-256 为 `0ebbed19f6ded4e4e52f967ad298ebb9677312fcbcec59ad1219117e63436a85`。此检查点尚无 Release、ASan/UBSan 或真实 Win11 结论。

GameProfile收尾（2026-12-09，P2-T01-S01/S02）：实现a2ac6b1已推送，远端提交/树/21个改动blob回读一致，本地干净fast-forward。固定该提交执行最终三配置，九条产品命令全部exit0；Debug/Release24/24、ASan/UBSan22/22，JSON7组含256混合树、asset10组1143、profile12组1083全部通过，98份输入前后相同。独立只读复核对照提交实际字节、三个census和原始日志，确认清洁配置来源和四冻结文件不变。辅助runner在测试完成后发生manifest路径拼接TypeError，原脚本/错误保留；单独finalizer修复后处理并重核已有记录/源码，exit0，无产品源码变更或测试重跑。S01/S02→DONE，S03真实Win11仍BLOCKED；[完整证据](evidence/2026-12-09-p2-profile.md)及两份原始归档保留全部范围和限制。下一独立工程为P2-T02，父任务/平台/AT统计不越级关闭。

GameProfile实现检查点（2026-12-09，P2-T01-S01/S02）：严格JSON/schema、精确来源、canonical hash、revision/copy及不可变PNG快照已集成；固定JSON3.12.0，新增有界zlib IDAT校验。完整Debug24/24，JSON7组含256混合树round-trip、asset10组1143、profile12组1083检查通过。初次严格编译的临时路径引用警告、首次23/24中的Mat构造测试夹具错误均保留；独立20,000层extensions复现旧序列化exit-11，预算前无复制预检后返回ResourceExhausted/exit0；贴边ROI、typed尺度规范化、zlib展开/尾部风险已补必要回归。98份C++/CMake输入与本次编译census一致；[机器记录及原始日志](evidence/p2-profile-implementation-checkpoint.json)随实现提交。此刻S01/S02仍IN_PROGRESS，下一步固定源码三配置矩阵。

GameProfile开工（2026-12-09，P2-T01）：从本地/远端一致的c06a563继续，四份冻结文件与6996d35基线一致。先锁定未发布schema v1的缺省/来源/数字契约，再并行实现严格JSON、PNG资产和独立测试，集成typed配置、不可变快照与revision/copy。使用既有Debian13/GCC14.2/FFmpeg7.1.5/OpenCV4.10，并按未改动的vcpkg baseline引入nlohmann-json3.12.0；计划Debug/Release/ASan/UBSan实际回归。开工记录不声称新代码已通过，真实Win11独立阻塞。

基础媒体基准收尾（2026-12-09，P1-T06-S01）：代码检查点4bb57dd已推送，远端提交/树/23个改动blob回读一致，本地干净fast-forward。随后固定源码执行最终三配置九条命令全部0；Debug/Release21/21、ASan/UBSan19/19，88输入前后不变，三配置clean-at-configure。最终Release五尺寸每份12帧、1预热+5测量，共360帧、229资源样本；65原始结果及独立11,590检查全部通过，输入/执行文件SHA不变。独立CLI中断与实际写错证明失败留存，生成器和验真器的负向检查另列；[当前证据](evidence/2026-12-09-p1-probe-decode.md)附原始记录和限制。S01→DONE，S02 Win11仍BLOCKED；四冻结文件与6996d35逐字节不变。

基础媒体基准实现检查点（2026-12-09，P1-T06-S01）：开工登记 `102352d` 已推送并回读。本增量复用生产probe/CPU reader，记录端点同窗CPU与原始内存采样；预热/失败/取消留存，JSON精确64位字段、Unicode路径和新目录拒绝覆盖。独立审查修复native哈希打开边界、reader预算上限不一致、异常轮次登记和未执行阶段不能写零的问题。完整Debug21/21，新增三套测试分别7组1730、5组95、4组75检查；88份构建census当前字节吻合。先提交代码及[原始Debug检查点](evidence/p1-probe-decode-implementation-checkpoint.json)，随后在固定源码上运行Release/ASan和五尺寸至少1+5次最终矩阵；该检查点不提前标S01 DONE。

基础媒体基准开工（2026-12-09，P1-T06-S01）：本地与远端main均为 `b79e25127d79a27a0cf014e061f042d78fd6148d`，工作区干净。按路线图追加S01宿主工程和S02真实Win11采证；当前Debian13/GCC14.2/FFmpeg7.1.5环境可继续。计划实现复用生产媒体模块的最小CLI、逐次时间/进程CPU/RAM原始采样、缺测与错误留存、安全新输出目录，以及五种合成尺寸至少一次预热和五次Release实测。实现、资源采集、独立夹具/验真并行，完成后运行相关测试与回归，及时提交推送并回读。四份冻结规范及平台门禁不变，本条不声称新代码或性能结果已通过。

完整呈现审计开工（2026-12-09，P1-T05-S04）：从本地及远端一致、工作区干净的 `67437c4` 继续。计划实现有限Matroska的全部普通FFV1/PCM S16LE完整扫描，逐原生Block/包/解码帧对应，精确统计PCM有效样本区间与全部呈现最小值；采用时创建严格新revision，重复/逆序仍保留异常。独立原生检查、真实多流夹具及集成测试并行开展，完成后运行宿主Debug/Release及ASan/UBSan回归并及时推送。开工时尚未取得本增量验证结果，四份冻结规范及Windows11门禁不变。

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

完整呈现审计与共同最小值增量（2026-12-09，P1-T05-S04）：从本地/远端已核对的 [67437c4](https://github.com/ncut-d1z/auto-cut-game-video/commit/67437c450c6bceb5fd29be58b72e2bc824f4c339) 继续。新增不可从公开DTO构造的 `CollectedTimelineEvidence`，支持有限Matroska中的FFV1视频和unlaced PCM S16LE音频；原生Block保存在有预算定长页，各普通A/V流以独立只读会话完整解码，按包物理位置绑定真实TrackNumber并核对raw PTS、载荷大小、每Block一帧和精确skip。只有所有普通流真EOF/drain、全部原生Block被唯一消费，且至少一个有效呈现时，才能取得共同minimum。选视频不缩小全流集合，不能用FPS或FFmpeg猜测补造原生时间。

`revisedFromTimelineEvidence` 重新核对同一原生文件/全流/revision及精确时间操作数，严格更新revision后采用 `VerifiedPresentationMinimum` / `CompletePresentations`；`reopenWithAuditedOrigin` 创建新reader和全新空索引，旧keys被拒绝，旧对象的位置/记录/像素不变。重复/逆序仍记录为issues，已知minimum不使时间查找变可靠，不继承视频尾证据或授予导出资格。PCM有效区间为raw时间加精确样本offset，完整丢弃Block不贡献起止；最大有效末时刻可来自较早物理Block。显式PCM BlockDuration须等于含padding的完整样本长度，96samples/48kHz仅2ms合格，1/3ms冲突保持Unknown。`audioIntervalsNotOrdered` 表示未满足按时间顺序且互不相交的条件，不断言实际重叠。

首次新target构建退出0，CTest为8/9组通过；失败来自新测试误把首两帧raw重复1000/1000ms预期为FFmpeg仍原样输出，独立检查实际为1000/1075ms。修正正例为实际保留的1000/1040/1040/900/1160/1200ms序列，并把原先首重复输入加入raw/decoded冲突Unknown反例，未放宽生产合同；随后target构建/CTest退出0、10组346检查通过。另有全部普通流总预算、恰好容量仍真EOF、空轨/全丢弃、exact18sample毫秒/纳秒区间、源冲突、取消和新旧revision实际回归。该初次失败及独立观测留证，不记成旧生产代码红绿修复。

最终完整媒体Debug/Release各18/18、ASan/UBSan16/16（core2+media14，bootstrap/smoke关闭）通过，九条configure/build/ctest均exit0，75份源码/构建输入前后SHA256一致。新增timeline evidence10组346与既有end boundary10组346为不同套件，均在三配置通过；其他既有测试完整回归。LeakSanitizer关闭未验证，第三方共享库未重新插桩，无Windows11运行证据。S04按原完成条件在已声明支持范围及明确限制下→DONE；16子项为11 DONE、5 BLOCKED，S05仍BLOCKED、父P1-T05仍IN_PROGRESS，43父任务、四份冻结规范及完整AT/OP状态不变。更广MP4/AAC/Opus/复杂priming按后续兼容和导出支持矩阵补证，下一可执行工作为P1-T06，尚未新增其子项或统计。实现版本为包含本条记录、源码和[完整呈现审计证据](evidence/2026-12-09-p1-timeline-evidence.md)/[机器记录](evidence/2026-12-09-p1-timeline-evidence.json)的同一提交，原始最终日志在 `artifacts/validation/timeline-evidence/final/`。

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

P2-T02开工增量（2026-12-13）：基线远端main为de5f156，独立生成 `acgv::vision` 的几何规划API与CMake单测，覆盖ROI互斥四组合、activeRegion不隐式限制全帧搜索、anchor裁剪、逐阶段空间降采样、SOURCE/ACTIVE参考尺度和analysis->source保守半开bbox，以及GUI变换逆映射。当前执行容器仅有GCC14.2和CMake3.31.6，无法直接git访问远端且缺OpenCV/FFmpeg/nlohmann锁定宿主依赖；对同声明类型的局部stub进行了严格GCC Debug/Release/ASan-UBSan编译运行，各28组断言成功，Release关闭NDEBUG后仍执行断言。未运行完整CMake/CTest、真实OpenCV匹配、Media FrameKey集成或Win11。原先P2-T01的固定版本测试只作为历史证据，不以本轮结果替代。S01/S02保持IN_PROGRESS，S03 BLOCKED；四份冻结文档未改。详情[受限测试证据](evidence/2026-12-13-p2-geometry.md)，与源码同提交。

## 7. 本轮交接结论

从 d15e4bd 接续，完成 P2-T02 的几何与采样、P2-T03 的单模板、多模板及试匹配服务宿主验证。P1 子项 12 DONE / 6 BLOCKED，P2-T01～T03 各 2 DONE / 1 BLOCKED。Windows 11 x64、MSVC、vcpkg 和多屏 DPI 等证据仍缺，P1～P8 父任务保持 0/40。四份冻结文档未改。

下一项为 P2-T04。开工时依 ROADMAP §2.1 细分宿主工作与原生验证，使用已验证的 P2-T03-S02 和 P1-T06-S01。以当前串行 CPU 结果为对照，先确定可重复比较的输入和等价性判据，再做工作区复用、分块与性能测量。保持默认原生分辨率、全部启用模板和完整候选范围。真实游戏样本及标注的评估仍在 P2-T05。

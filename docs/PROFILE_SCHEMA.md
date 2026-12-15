# GameProfile schema v1 实现约定

日期：2026-12-09。P2-T01实现前登记；上游为冻结的概要设计§5.2/5.3、详细设计§5.1/5.3.2/5.3.3/13。本文细化尚未发布的数据schema，不修改四份冻结规范或未校准的OP-02/03参数。实现与验证状态由[PROGRESS](PROGRESS.md)维护。

## 1. 字段、版本和草稿

只接受整数 `schemaVersion: 1`，其他版本明确不支持。顶层必需 `profileId`、`revision`、`name`、`referenceSize`、`templates`、`analysis`、`temporal`、`boundaries`。ID/revision为非空无控制字符的UTF-8稳定字符串，revision是调用者提供的不透明版本，不自动用当前时间生成。显示名为字符串；模板名称非空。未知顶层及嵌套字段拒绝并指出JSON Pointer，只有顶层 `extensions` 对象可保存任意受预算限制的JSON扩展。

模板保留冻结字段 `id`（C++成员为templateId），所有矩形保留 `[x,y,w,h]` 数组，锚点保留 `region`。必需字段：id/name/eventType/enabled/image/assetHash/referenceFrame/sourceRoiPx/method/preprocess/threshold/scaleMode。`templates: []` 或未配齐启用START/END是合法草稿；缺必需字段、错误枚举、错误类型、重复ID及非法数值仍是错误。

解析和保存草稿不访问文件。正式分析调用 `freezeProfile`，要求至少各启用一个 START 和 END，验证所有引用（包括禁用模板）的实际 PNG、hash、尺寸，随后检查启用模板的方法相关精确零分母。

试匹配调用 `freezeTrialProfile`，只需启用一个模板。两类快照使用相同的结构、资产和预算检查。试用时在匹配阶段按实际尺度检查方差和能量，使编辑器可以收到具体的低纹理警告与无效候选计数。快照及检测结果带有运行时用途 `Automatic` 或 `Trial`，不改动 schema v1、revision 或规范化内容 hash。不得只凭 hash 判断快照用途。

## 2. 缺省和null规则

| 字段 | 省略 | 显式null | 非空值 |
|---|---|---|---|
| activeRegionNormalized、searchRoiNormalized、searchAnchor | 无该配置 | 同省略 | 严格校验；两搜索ROI非空互斥；仅有activeRegion不缩小全帧搜索 |
| coarseThreshold | 复用threshold | 复用threshold | 方法范围及粗/精阈值方向检查，包括DENSE草稿 |
| referenceActiveSize | 使用该模板referenceFrame.displaySize | 拒绝 | 正int32 width/height |
| scaleBasis | SOURCE | 拒绝 | SOURCE或ACTIVE |
| FIXED/REFERENCE_SIZE的scales | `[1.0]` | 拒绝 | 只允许单元素1 |
| MULTI_SCALE的scales | 拒绝 | 拒绝 | 非空有限正数；保留首次出现顺序去重，预算先按输入候选数量检查 |
| analysis.spatial或其中阶段 | NATIVE | 拒绝 | 每阶段独立NATIVE/MAX_FIT；不存在运行模式隐式降采样 |
| NATIVE maxWidth/maxHeight | 空 | 空 | 拒绝非空上限 |
| MAX_FIT maxWidth/maxHeight | 空 | 空 | 至少一个正int32上限 |
| DENSE coarseHz/refineMarginMs | 空 | 空 | 类型正确即保留但忽略；不施加粗检测专用正值语义 |
| COARSE_TO_FINE coarseHz/refineMarginMs | 拒绝 | 拒绝 | 有限正频率、非负整数毫秒；没有5Hz/1500ms全局默认 |
| minMatchDurationMs/maxMatchDurationMs | 无限制 | 无限制 | 非负int64，双方存在时min≤max |
| extensions | 空对象 | 拒绝 | 对象；未知扩展的JSON值与数值类型保留 |

temporal的minHits/minDurationMs/maxGapMs及boundaries的全部字段必需，不采用设计示例的业务数值作为默认。minHits正，间隙/时长/pre/post非负，偏移允许负，anchor仅FIRST_HIT/LAST_HIT。普通归一化矩形在完整显示栅格的[0,1]内；锚点offset允许负且为有限double，PIXELS也不要求整数。锚点width/height必须正且有限；NORMALIZED大于1在本阶段可表达，后续映射按冻结规则诊断裁剪/越界，不将“建议≤1”升级为schema硬限制。

## 3. 精确数字和JSON语法

解析拒绝重复键、非法UTF-8、尾随内容/注释、raw NUL、非有限值、整数溢出以及非零浮点字面量下溢为0。整数语法不得通过double中转；int64/uint64范围外的整数字面量拒绝。浮点参数使用有限binary64；数学上不同但舍入到同一binary64的值视为该参数同值。

冻结示例中的尺寸、minHits、毫秒等仍是JSON整数，不能写成字符串、布尔或1.0。C++解析保留int64整数精度；JS消费这些字段时需使用保留大整数的解析器。来源文件身份/大小、原始PTS、displayIndex和timelineRevision等64位传输字段使用规范十进制字符串：不允许`+`、前导零、空白、`-0`，仅允许范围内的0或非零起始整数。时间基num/den为正int32；不从FPS补时间或索引。

JSON预算默认4MiB输入/规范化输出、深度64、节点100000、单字符串1MiB、字符串总字节4MiB。Profile默认最多256模板、每模板256个输入尺度。预算属于调用方运行限制，不写进profile，不承诺第三方分配或进程RSS上界。

## 4. 参考帧来源

每个 `referenceFrame` 必需以下结构，重复sourceId/streamIndex/timelineRevision必须与frameKey一致；内部只保留一个FrameKey，避免两份值漂移。

```json
{
  "sourceId": "source-1",
  "sourceIdentity": {
    "kind": "POSIX_DEVICE_INODE",
    "volumeOrDevice": "1",
    "fileIndexOrInode": "2",
    "fileSizeBytes": "12345",
    "lastModified": {"secondsSince1970": "0", "nanoseconds": 0}
  },
  "streamIndex": 0,
  "timelineRevision": "1",
  "frameKey": {
    "sourceId": "source-1", "streamIndex": 0, "timelineRevision": "1",
    "displayIndex": "0", "originalPts": "0", "bestEffortPts": "0",
    "timeBase": {"num": 1, "den": 1000}, "timestampQuality": "ORIGINAL"
  },
  "displaySize": {"width": 1920, "height": 1080},
  "displayTransform": {"status": "UNSPECIFIED"},
  "sampleAspectRatio": null
}
```

另一身份kind为`WINDOWS_VOLUME_FILE_INDEX`，其lastModified为 `{"ticks100nsSince1601":"0"}`；kind和mtime类型须对应。Unix纳秒范围0…999999999。历史来源可跨平台加载，不能因当前宿主不同而丢弃身份。原媒体路径由工程sourceId关联维护，模板加载不重新打开原媒体；这些是声明的来源记录，并不独立证明PNG确实来自该帧。真实截图与源像素证明由后续媒体/GUI流程负责。

frameKey的displayIndex/originalPts/bestEffortPts允许省略/null，其他字段必需；复用core的FrameKey校验。timestampQuality仅ORIGINAL/BEST_EFFORT/UNAVAILABLE/UNRELIABLE，必需原始时间存在性按既有core合同。未知索引保留未知，不能从局部预览计数制造全局索引。

displayTransform必需status（UNSPECIFIED/IDENTITY/REQUIRES_NORMALIZATION），可选matrix（9个int32）、matrixSource、rotationDegrees、rotationTag、rotationTagSource、rotationTagDegrees；可省略/null，各自按类型校验，角度有限。原矩阵/标签保留，不把角度提示当作完整可逆变换证明。sampleAspectRatio省略/null为未知，否则正int32有理数。sourceRoiPx严格在该参考帧displaySize内，并与PNG尺寸一致；不使用全局referenceSize替代单模板尺寸。

## 5. PNG、路径和不可变快照

image为UTF-8斜杠分隔相对`.png`路径；拒绝绝对路径、盘符/UNC、反斜杠、空/点/上级组件、Windows保留名、尾点/空格、特殊文件以及符号链接/reparse组件。根目录使用原生锚定句柄，读取前后核对同一文件身份/大小/修改时间。assetHash为64位小写十六进制SHA-256，针对编码PNG字节。

当前受验证PNG策略：非交错8-bit灰度或RGB。逐chunk CRC、IHDR/尺寸/结构和预算先于OpenCV解码；明确拒绝alpha/tRNS、palette、16-bit、交错、APNG及未验证颜色/压缩附加语义。tEXt/pHYs/tIME仅保留为被忽略的安全附加chunk，不能改变像素方向、色彩或坐标。IDAT经zlib流式预检，以固定64KiB scratch确认展开总长恰好为声明扫描线（每行filter字节加像素），验证filter字节、Adler/流尾并拒绝多余展开或尾部压缩字节；逐块检查取消，再交给OpenCV解码。实际解码结果再次验证类型/尺寸并独立复制为只读BGR raster。单资产默认16MiB编码、16Mi像素、64MiB显式raster总预算（native+BGR），路径最多32组件；快照默认累计引用编码字节64MiB及受控raster同时存活峰值128MiB（先前保留BGR加当前native/BGR或BGR/GRAY）。固定inflate scratch、库状态/分配器开销另计，不承诺RSS上限。

每个引用逐一校验，不能因hash相同而跳过另一个路径或sourceRoi尺寸。禁用模板仍保留并验证资产，但不参加START/END和方法相关退化检查。正式快照的 CCOEFF 拒绝各通道空间上均为常量的输入，CCORR/SQDIFF 拒绝全零能量；灰度路径先按OpenCV BGR→GRAY预处理。配置阶段只判精确数学退化。候选资格及警告见 [ROADMAP §3.3.3](ROADMAP.md)。

ProfileSnapshot私有构造，持有独立GameProfile值拷贝及shared_ptr<const TemplateAsset>；公开接口不泄露可写像素或cv::Mat。后续修改原profile、复制品或源PNG不会改动已冻结对象；下一次加载仍必须重新验证文件。复制profile必须显式提供新profileId、revision和名称，原配置保持不变；不同profile可使用同一revision字符串。修订同一profile使用expectedRevision比较并要求严格不同的新revision，失败返回Conflict。该接口只负责内存值语义，磁盘原子保存/持久化事务在P6实现。

## 6. 规范化与内容hash

项目canonical v1先按typed schema补齐以上缺省、去重尺度，随后固定对象键排序、保持数组顺序、规范有限数字及UTF-8转义，浮点负零规范为正零。extensions内部整数1与浮点1.0保留类型差异；不保留输入空白、键次序和数值字面拼写。它不是RFC8785承诺。canonical输出再次受预算限制。直接编辑typed对象产生的extensions也先做不复制的迭代预算检查，避免拒绝前的深DOM复制耗尽栈；修订replacement同样先检查再复制。

内容hash为 `serializeGameProfile` 返回UTF-8字节的SHA-256；覆盖profileId/revision、参数、来源和各assetHash。快照只有在实际资产哈希校验后产生。固定schemaVersion和规范化规则，不因容器偶然迭代顺序改变hash；修改原配置不能改变旧快照hash。

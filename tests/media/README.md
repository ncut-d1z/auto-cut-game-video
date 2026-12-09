# Synthetic media integration tests

## 当前新增：源指纹与基础基准（2026-12-09）

`media.source_fingerprint` 5组95检查覆盖原生句柄绑定SHA-256、已知答案、真实文件替换/修改、FIFO/设备及取消。生产快照与只读打开规则共享，输入不修改。

启用 `ACGV_BUILD_BENCHMARK=ON` 后追加 `diagnostics.process_metrics`（4组75检查）和 `benchmark.probe_decode`（7组1730检查）；固定代码4bb57dd的完整Debug/Release各21/21、ASan/UBSan19/19通过。五尺寸作者仅显式扩展到4096像素/16帧，原小夹具默认仍512像素/16帧；Release实际1+5重复、原始采样及独立验真见 [基准证据](../../docs/evidence/2026-12-09-p1-probe-decode.md)。历史章节中的测试数量按对应检查点保留，不与当前计数混淆。


Most playable fixtures are authored with the FFmpeg C API. The PCM native-timing
fixtures directly author finite EBML/PCM structures. The video-end and complete
presentation-audit fixtures
encode FFV1 payloads with the C API and author finite EBML around those unchanged
payloads. Independent raw inspection and FFmpeg C API demux/decode validate both
authoring paths. These tests do not
invoke `ffmpeg.exe`, download media, or read the user's recordings. Each CTest
integration run creates an isolated temporary directory and removes only that
directory on exit. The separate adversarial-timeline, video-end and complete
presentation-audit inspectors deliberately
preserve their new output directories and observation logs for review.
The separate container-bounds unit program authors minimal byte structures
directly. Those structures are not complete playable recordings and are never
presented as codec/decode evidence.

## Fixtures and independent truth

| Fixture | Authoring truth | Validation |
|---|---|---|
| Matroska / FFV1 / BGR0 | 65×49 pixels, six CFR frames at 2000, 2040, 2080, 2120, 2160, 2200 ms | Native odd dimensions, nonzero timestamps, all BGR bytes exact |
| Matroska / FFV1 / BGR0 VFR | Seven frames at 700, 741, 806, 831, 944, 1001, 1153 ms | PTS authority independent of average FPS; exact frame-specific pixels |
| MP4 / native MPEG4 / YUV420P | 64×48, thirteen 25 Hz frames; explicit I/B/B/P pattern; BT.709 matrix/primaries/transfer and limited range | PTS/DTS packet reordering, presentation order, delayed frames drained at EOF; neutral-chroma pixels within a fixed ±4 code-value tolerance |
| Matroska / FFV1 / 2:1 SAR | Same 65×49 native raster and lossless pixels, explicit 2:1 sample aspect ratio | Stream metadata and decoded frames retain SAR; pixels are not stretched or resized |
| Matroska / FFV1 / unsupported color tags | Three separate files with P3-D65 primaries, linear transfer, or PQ transfer | An independent FFmpeg probe first verifies persisted tags; production decoding returns `Unsupported` and preserves error/EOF separation |
| Matroska / FFV1 / YUV420P chroma pair | Identical constant Y/V and a vertical U edge, encoded once with LEFT and once with CENTER chroma location | Independent demux verifies both tags; converted BGR differs near the edge and remains identical in distant constant-color regions; labels survive |
| Matroska / six streams | Two FFV1 videos at distinct sizes, SAR and 1000/1100 ms origins; mono/stereo 48 kHz PCM at 1500/1750 ms; SRT at 1200 ms; a text attachment | Complete inventory, original metadata bytes and dispositions, distinct offsets, deterministic default and explicit ordinary-video selection, read-only source identity |
| MP4 / MPEG4 and PNG cover | Four main-video frames plus a 16×16 PNG `attached_pic` | Independent demux verifies a real cover attachment; cover is inventoried but cannot become the selected ordinary video |
| MP4 / display matrix | Main video carries the authored nine fixed-point values of a 90° display rotation | Probe retains the raw matrix, provenance and signed angle; the current reader explicitly refuses normalization |
| Matroska / truncated finite Segment | The complete six-frame FFV1 source is copied only up to the independently inspected first or third packet position; the original finite Segment declaration remains | A missing declared portion produces a structured error instead of successful EOF |
| MP4 / truncated faststart payload | C API remux places the complete seven-sample metadata before a finite `mdat`; the copy stops before packet three | The full metadata/sample-count hint cannot turn missing media bytes into successful EOF |
| Matroska / same-size SimpleBlock damage | The third Block's track/timestamp/flags and part of its coded data are overwritten with zero or `0xff`, leaving file size and finite Segment extent unchanged | Invalid Block framing produces a structured error instead of quietly ending after the preceding frames |
| Matroska / valid unknown-size Segment | Only the finite Segment's size VINT is changed to its same-width unknown-size representation; all six authored frames remain | Valid open-ended input still decodes, while probe diagnostics explicitly state that the limited declaration scan cannot establish intact media |
| Matroska / FFV1 / duplicate PTS | Six distinct lossless pictures at 1000, 1040, 1040, 1080, 1120, 1160 ms | Independent C API demux and CPU decode confirm both equal-PTS frames; their distinct global display indexes select the correct pixels during replay |
| Matroska / FFV1 / negative PTS | Four lossless pictures at -40, 0, 40, 80 ms | Original packet/frame timestamps survive without clamping; sequential indexing and replay retain the authored frame identities |
| Matroska / FFV1 / real reversed PTS | Six unchanged coded pictures at 1000, 1040, 1020, 1120, 1160, 1200 ms; only a non-key Block timestamp changes | Independent demux and CPU decode confirm original/best-effort reversal and exact pixels; production indexing keeps all frames, refuses time lookup and verifies from-start location |
| Matroska / FFV1 / real missing PTS | Six unchanged coded pictures; adjacent pictures 1/2 share a valid Xiph lace with no default duration; timestamps are 1000, 1040, absent, 1120, 1160, 1200 ms | Both original and best-effort PTS are genuinely absent on picture 2; production preserves unavailable time, avoids bridging boundaries and replays the global frame identity |
| Matroska / PCM_S16LE / sample markers | Mono 48 kHz, 96 samples per block at a 1000 ms origin; unpadded, 17-sample leading skip, whole-block skip, and end-discard cases | Independent manual/default decoding distinguishes raw samples from one application of padding; production retains exact sample offsets and requires true drain EOF for an empty presentation |
| Matroska / PCM_S16LE / padded fixed lace | Two 96-sample pictures in one BlockGroup with a 4 ms duration; 17 or 96 samples are silent padding at the whole Block's beginning or end | Packet positions prove shared Block identity; actual FFmpeg repeats skip data on both packets, so production keeps padded-lace evidence `Unknown`; an unpadded control remains usable |
| Matroska / PCM_S16LE / nanosecond time base | One 192-sample block with raw PTS 1,000,000,000 at 1/1,000,000,000 seconds and 17 leading samples | Original operands remain unchanged; exact reduction and sample-offset addition produce 48,017/48,000 seconds without millisecond rounding |
| Matroska / raw CodecDelay | 48 kHz PCM with 1 ms timestamp ticks and an authored 1 ns or 10,000 ns delay, independently inspected before demux | Within these fixtures, FFmpeg exposes zero initial padding and unchanged first PTS; the diagnostic observation remains available, while the strict snapshot cannot authorize adoption |
| Matroska / raw sub-sample DiscardPadding | Signed ±1 ns and ±354,167 ns at 48 kHz | Independent raw inspection retains nanoseconds; FFmpeg reports zero or 17 skip samples; the strict snapshot rejects the hidden remainder |
| Matroska / exact DiscardPadding | Signed ±375,000 ns, exactly 18 samples at 48 kHz, with millisecond and nanosecond TimestampScale | Leading padding yields 48,018/48,000 seconds; trailing padding does not shift the first sample; raw fields and PCM bytes survive |
| Matroska / oversized integer skip stress | Signed ±268,435,456,000,000 ns, corresponding to 3×2^32 samples | FFmpeg's 32-bit skip fields truncate to zero; qualification refuses the input. Padding exceeds its Block, so this is an unsupported structural stress case, not playable priming evidence |
| Matroska / first frame later than a subsequent frame | Unchanged FFV1 pictures begin at 1000 ms, with a later picture at 900 ms | Adoption retains an observed-first reference of 1000 ms; −100 ms relative time and the real index anomaly remain, without a global-minimum or final-boundary claim |
| Matroska / FFV1 / explicit video end | Six unchanged lossless pictures; raw TrackNumber 9, final PTS 1200 ms, explicit final BlockDuration 75 ms, distinct 40 ms DefaultDuration and 1240 ms Info.Duration hint | Raw inspection and direct C API decode preserve the declarations and pixels; production confirms 1275 ms only after complete EOF/index-to-Block correspondence |
| Matroska / FFV1 / missing or zero final duration | Same six pictures with absent or zero final BlockDuration and a 40 ms DefaultDuration | Actual FFmpeg still exposes a positive 40 ms final duration; production keeps the tail unknown |
| Matroska / FFV1 / VFR and nanosecond tail | Authored irregular starts and explicit integer duration under millisecond or nanosecond clocks, including a one-nanosecond independent case | Exact raw timing survives without FPS interpolation or millisecond rounding; registered integration and independent matrices retain their distinct inputs/counts |
| Matroska / FFV1 / ambiguous tail timing | Last two pictures laced into a 115-tick Block; oversized uint64 duration; earlier explicit duration overlaps the next start | Direct observations retain all pictures, including 57/58 split durations and uint64-max to int64-max exposure; production refuses one-Block/one-frame ambiguity, range overflow and unexplained overlap |
| Matroska / FFV1 / Cluster Timestamp after Blocks | Timestamp deliberately follows Block elements, deviating from the recommended layout order; coded pictures remain unchanged | The host demux/decoder actually exposes zero PTS for every frame; native prepass can resolve the stored timestamp, but production correspondence cannot qualify this timing |
| Matroska / FFV1 + two PCM tracks / complete presentation audit | Raw TrackNumbers 9, 17 and 31; six video pictures plus two four-Block mono 48 kHz/96-sample audio streams with distinct offsets | Independent raw/packet physical binding, original frame times, all pixels/samples and true per-stream drain; video selection cannot exclude another stream from the common minimum |
| Matroska / later-earlier and repeated full-sequence times | Unchanged payloads with later video/audio starts at 900 ms, duplicate starts, and an audio maximum valid end before the last physical Block | Full-scan minimum remains distinct from first observation; raw order issues remain visible, and maximum PCM end is computed over every valid sample interval |
| Matroska / complete PCM discard and whole-Block duration | Exact ±375,000 ns (18 samples), whole ±2 ms (96 samples), empty track and explicit 1/2/3 ms BlockDuration | All three duration declarations still decode 96 samples; only 2 ms agrees with the complete Block, including later-discarded samples; valid endpoints use exact sample offsets |
| Matroska / mixed A/V Timestamp-after-BlockGroup pressure | Same original A/V timing and unchanged payloads, with Timestamp after each BlockGroup | Actual video PTS are 0, 75, 150, 225, 300, 0 ms and both audio streams are zero; this differs from the earlier SimpleBlock pressure fixture and cannot qualify raw/decoded correspondence |

The generator defines each frame's timestamps and pixels before encoding.
Expected stream ticks account only for the muxer's time-base choice; they are
never obtained from the production reader. FFV1 output is lossless. The MPEG4
tolerance is declared above before execution and covers lossy coding and integer
range conversion; it is not an output-quality acceptance threshold.

The positive FFV1/MPEG4 main-video fixtures explicitly use BT.709 SDR primaries and transfer. Their
decoded provenance labels are checked as well as pixels. Negative color cases
verify safe refusal only; they do not claim that P3, linear, or HDR normalization
has been implemented.

The chroma pair checks that the effective sampling-position option participates
in conversion and is not bypassed by a library fast path. It is not a complete
color-management or perceptual-quality oracle. The ordinary MP4 pixel tolerance
remains unchanged.

Required encoders are checked explicitly. If a library lacks FFV1, native
MPEG4 or PNG encoding, fixture creation fails with a diagnostic; missing coverage is
not counted as a pass. These fixtures do not establish support for all codecs,
HDR, high bit depth, rotations, cropped display rasters, general audio
decoding/playback or export. The limited PCM start-evidence policy is described
below; it does not establish support for arbitrary audio priming or CodecDelay.

The multistream generator uses Matroska's `default_mode=passthrough` so the muxer
cannot invent default dispositions. It exercises a default second video, two
default videos, and no default videos. Independent demux checks those cases
before production selection is tested. PCM channel counts and metadata are
preserved, while the actual Matroska PCM speaker order remains unspecified;
the test rejects a fabricated mono/stereo speaker mask. FFmpeg may report an
unknown-codec diagnostic for the intentional plain-text attachment, and an
unspecified timescale for MP4 cover art. These diagnostics are retained in the
test log; the authored attachment and cover must still be present and checked.

Damaged-container offsets come from a separate C API packet inventory of each
complete fixture. They are not hard-coded offsets from a prior run. The tests
first decode the complete control to its independently authored frame count.
For Matroska, `AVPacket.pos` in this fixture points to the Block TrackNumber
VINT, four bytes before the coded frame data. The same-size mutation therefore
tests damaged Block headers and partial data, not an isolated coded-payload
checksum failure. These examples do not establish exhaustive corruption
detection, validation of every nested container field, or completeness of an
unknown-size/open-ended recording.

`timeline_fixture.cpp` creates a regular lossless FFV1 seed and remuxes it with
explicitly requested timestamps through the C API. A separate direct demux and
CPU decoder inspect the resulting packets, raw frame PTS/best-effort PTS and
frame-specific pixel identifiers before the production indexed reader is tested.
Fixture-writing success alone is not evidence that an anomaly survived muxing.

Real duplicate and negative PTS remain covered by `timeline_fixture.cpp`. In its
earlier FFmpeg 7.1.5 feasibility run, a missing second packet timestamp was
automatically replaced with `1001` ms after an initial `1000` ms packet, and the
muxer rejected a reversed `1040` to `1020` ms timestamp. Those failed authoring
routes remain historical observations, not evidence that the anomalies survived.

`adversarial_timeline_fixture.cpp` now supplies independently verified real
missing/reversed Matroska recordings. The reversed case changes only the signed
timestamp bytes of one non-key SimpleBlock in a CRC-free control. The missing
case rebuilds finite Info/Tracks/Cluster elements, explicitly permits lacing,
omits optional DefaultDuration and puts two contiguous pictures in one Xiph
lace. All enclosing sizes are rebuilt and no stale SeekHead/Cues are retained.
The subsequent lace timestamp is underdetermined under
[RFC 9559 §10.3.5](https://www.rfc-editor.org/rfc/rfc9559.html#section-10.3.5).
Both cases compare all coded packet bytes with the control, inspect actual
original/best-effort timestamps without changing packet/frame fields or enabling
GENPTS, verify every decoded BGR byte and preserve the source bytes. Production
`locate_tests.cpp` then exercises indexing, unreliable time lookup and exact
from-start fallback with those same recordings. Constructed conflicting and
producer-unreliable `FrameKey` cases remain metadata-only tests.

The standalone `tests/tools/adversarial_timeline_inspector.cpp` also preserves
native MPEG2/MPEG4 elementary-stream observations. MPEG2 has absent original PTS
on all six pictures but absent best-effort PTS only on the final picture; MPEG4
reconstructs both timestamps on all six. These controls do not expand the
product's MP4/Matroska whitelist, and are not substituted for the real missing
Matroska production regression. The inspector is not a registered CTest program
and calls direct FFmpeg APIs without linking the production media/index code.

## Timeline and replay contracts

The origin model retains exact raw timestamps and collects candidates from the
container and every ordinary audio/video stream. Changing the selected video
does not independently rebase those streams. Metadata alone yields an `Unknown`
or `Provisional` origin; relative-time conversion does not promote it to trusted
evidence. Replacing an origin requires the same source and a newer, matching
`timelineRevision`. Relative-time arithmetic subtracts the exact rational
operands before applying the requested rounding once.

The sequential index stores fixed metadata records in pages of 256 records and
retains no pixels. Its byte budget covers requested page allocations, including
record capacity and page linkage, with a separate record-count limit. It excludes
the index object, origin/native-snapshot binding, allocator bookkeeping and
caller-owned pixels; it is not a process-RAM promise. Zero capacity can hold an
empty index; a frame is returned only after its metadata has been accepted. Validation or allocation
failure preserves the accepted prefix and its existing boundaries.

Raw original/best-effort PTS and producer quality remain unchanged in the index;
additional reliability status and issue flags record anomalies. An interior
half-open interval ends only at the immediately following reliable, strictly
later display start. Missing or unreliable frames are not bridged. A normal
drained EOF marks the scan `Complete`, while the final frame's end remains
unknown; a duration hint is not promoted to a trusted final boundary. The
separate opt-in native video-end audit described below may subsequently install
a verified final end within its supported scope.
`Cancelled` and `Failed` retain distinct incomplete-prefix states.

Replay opens a separate sequential session and decodes from the beginning. It
compares accepted-prefix `FrameKey` values and format epochs, including the
target's global display index and raw timestamps. It also checks native file
identity, size and modification time against the opened source snapshot before
and after replay. Accepted prefixes can be replayed while the original scan is
building, complete, cancelled or failed, without changing its position or index.
`replayFrame` remains the linear correctness baseline. `locateFrame` can instead
seek in an independent session when the complete index has strictly ordered
original timestamps, a single format epoch and a SHA-256 proof for every frame.
The proof includes BGR pixels, dimensions/stride, SAR and pixel/color provenance
using length-delimited, fixed-endian values. Hashing checks cancellation in
1 MiB blocks. Both local and from-start paths verify this proof.

A decoder key-frame flag is only a candidate. After `avformat_seek_file` and
codec flush, local frames carry no global display index until raw timestamps,
full keys, format and content proof align with the completed index. An
unverifiable or over-budget attempt is discarded before a fresh from-start
fallback; cancellation and stale-source conflicts propagate directly. The
reported work count covers successfully produced BGR frames, not FFmpeg's
stream-info probing, failed conversion work or total I/O. It is not by itself
an end-to-end speed measurement or a stateful preview cursor.

## Limited start-evidence contracts

`collectStartEvidence` opens a fresh native read-only session for every ordinary
audio/video stream and verifies the same source identity, size, mtime and
source/revision across scans and before returning. Video selection cannot omit
other ordinary streams; covers, subtitles and attachments do not participate.
The verified paths currently cover FFV1/MPEG4 video and Matroska PCM_S16LE
audio. Other codecs and MOV/MP4 audio edit-list/priming semantics stay
`Unsupported` instead of disappearing from the report.

PCM uses `SKIP_MANUAL` and retains raw frame PTS plus the exact sample offset.
Wholly discarded blocks are decoded without inventing a first sample; an empty
presentation requires actual demux EOF and decoder drain EOF. The 17/48000-second
case verifies that skips are applied once and are not first rounded into the
millisecond stream clock. The nanosecond case reduces the concrete rational
operands before combination, keeps the original raw fields and produces the
exact 48,017/48,000-second result. If the current integer representation or
evidence policy cannot establish an exact result, it retains the operands and
reports `Unknown`.

`DiscardPadding` applies to the whole Matroska Block under
[RFC 9559 §5.1.3.5.7](https://www.rfc-editor.org/rfc/rfc9559.html#section-5.1.3.5.7).
The real fixed-lace fixtures contain explicitly silent padding and independently
identified remaining samples. They demonstrate that the pinned FFmpeg can copy
the Block's skip data onto both lace packets and that automatic trimming can
even discard every frame while valid samples remain. Production checks the next
selected packet's physical Block position, or true drained EOF, before accepting
padded evidence. Padded laces, unknown Block positions, cross-frame skip and
unverified initial-padding/delay semantics remain `Unknown`; an unpadded first
lace has a separate positive control. This scope does not claim general
CodecDelay, AAC/Opus priming or tail-trimming support.

Per-stream states distinguish `Observed`, `EmptyAtEof`, `Unknown`, `Unsupported`
and `BudgetExhausted`. `commonCandidate` requires every ordinary stream to be
Observed or EmptyAtEof and at least one actual observed start. It never changes
the existing origin, timeline revision or index, and it does not establish a
global minimum in the presence of later reversed timestamps. This diagnostic
API leaves the existing origin/revision unchanged; final-frame end boundaries
remain unknown. Adopting an observed-first reference uses the separate immutable
and more restrictive collection described below.

Work budgets aggregate the explicit packet/byte/frame loop across all scans,
including packets from other streams. They exclude InputSession opening,
container checks and FFmpeg stream-info probing. The independent
`maxDecodedFrameBytes` observes one returned AVFrame's `buf`/`extended_buf` sizes
after receive; it does not reuse the packed-BGR output budget or prevent FFmpeg
allocation. Neither budget claims to bound all I/O, internal decoder memory or
process RSS. Exhaustion keeps partial evidence without a common candidate;
cancellation, changed sources and actual I/O/decode failure remain errors.

## Native timing qualification and adopted references

`collectStartEvidenceSnapshot` first runs the real diagnostic collector, then
qualifies native Matroska timing before constructing `CollectedStartEvidence`.
The handle has no public default or DTO constructor and exposes only a const
report. Copies and moves share immutable data, including a valid moved-from
handle. Editing a copied display report cannot change the retained collection.
The original `collectStartEvidence` continues to describe FFmpeg's actual
decoded fields; its exact integer arithmetic cannot recover precision already
lost when native timing was converted into those fields.

The qualification pass requires the supported finite declaration scope,
default TrackTimestampScale, zero raw CodecDelay/TrackOffset/SeekPreRoll and
exact integer PCM sample clocks. Raw signed DiscardPadding is bound to the true
TrackNumber's sample rate, must represent an integer number of samples, and
must fit the uint32 skip field without narrowing. Unsupported track/Block
semantics conservatively disqualify that media type. Unknown-size or incomplete
traversal cannot qualify; a non-Matroska snapshot currently reports
`Unsupported` for adoption while existing decoding/observation remains available.
Finite out-of-bounds declarations, actual I/O failures and cancellation stay
structured errors.

`timing_policy_fixture.cpp` directly authors finite Matroska timing declarations
and raw PCM markers. Separate raw-container inspection and direct FFmpeg demux
and manual decode establish both the stored values and the exposed values.
Every PCM packet payload and decoded sample is compared with authored truth.
At 48 kHz with 1 ms timestamp ticks, the real 1/10,000 ns CodecDelay cases expose
zero initial padding and no first PTS offset. These observations depend on the
authored sample rate and time base; they do not generalize to finer clocks or
other rates. Signed 1 ns padding becomes zero samples; signed 354,167 ns becomes
17 samples despite its nonintegral remainder. Those diagnostic observations
remain meaningful, but the strict snapshot cannot authorize adoption. Signed
375,000 ns provides an exact 18-sample positive control under both millisecond
and nanosecond clocks. The uint32 wrap stress separately uses padding larger
than its Block and is explicitly not a valid-playback or priming-support claim.

The native pass has independent fixed limits: 1,048,576 headers, 64 MiB actually
read (including repeated headers and stored-element comparisons), and 4,096
tracks. It skips opaque coded payloads and restores the borrowed FILE position
on success, error, cancellation and budget exhaustion without modifying AVIO's
cache. The registered tests exercise header-budget exhaustion and FILE-position
restoration; the other limits are not claimed as exhaustively stress-tested.
These counters exclude earlier probe/decoder work and are not total I/O or RSS
limits. Completion covers the inspected finite declarations, not payload/CRC
integrity, a trusted media tail or long-recording performance.

`TimelineOrigin::revisedFromDecodedStarts` requires the same source and captured
revision, complete native snapshot binding and the complete ordinary A/V
inventory. It recomputes each observed raw-PTS-plus-sample-offset time and the
common candidate instead of accepting report summary flags. Every stream must
be observed or presentation-empty at true EOF, with at least one actual start.
Unbound synthetic metadata, omitted streams, changed files, partial/unsupported
evidence, all-empty presentation and nonincreasing revisions are rejected.
Even an equal numeric reference requires a strictly newer revision.

`reopenWithDecodedOrigin` prepares a separate reader and a fresh empty index for
that revision, retaining the selected video. New frames carry the new revision;
old FrameKeys return `Conflict` before replay I/O. Success and failure preserve
the old reader's position/index, and the caller explicitly installs the new
owner. Separately retained historical readers are not globally revoked.
Reusing old-revision evidence for another revision is rejected; a new actual
collection can establish the next explicit revision.

The resulting `ObservedFirstPresentation` / `DecodedFirstPresentations` state
records adoption of a first-presentation reference. It does not establish a
globally verified minimum, complete timeline order, a trusted tail or export
eligibility. A real later 900 ms frame remains earlier than the adopted 1000 ms
reference: its −100 ms relative time, reversed index status and rejected reliable
time lookup survive. Absolute negative playback timing stays unqualified under
this native policy while the diagnostic API preserves its raw negative PTS.
This origin-adoption path leaves the final frame's exclusion time unknown;
the separate video-end audit does not upgrade the origin state.

## Explicit video-end evidence and boundary lookup

`IndexedVideoReader::verifyEndOfMedia` is an explicit audit after actual demux
EOF and decoder drain. It requires a complete nonempty index, strictly ordered
reliable original PTS, one format epoch and a replay proof for every frame. A
fresh read-only InputSession must match the captured source, revision, native
identity/size/mtime and ordinary A/V inventory. The initial scope is one ordinary
FFV1 video in finite Matroska, qualified native clocks, unlaced Blocks and no
reference/dependency declarations. Raw Block ordinals, count and exact starts
are matched against the complete decoded index.

The final Block must contain an explicit positive BlockDuration with a duration
and exact end representable in signed 64-bit ticks. Earlier explicit durations
cannot extend beyond the next frame start; unexplained overlap remains unknown.
DefaultDuration, Info.Duration, average FPS and packet/frame duration hints do
not authorize the final boundary. A private transaction fills only the last
record's end and `verifiedVideoEnd`, retaining raw TrackNumber, Block offset,
last start, duration and evidence basis. Potentially allocating result creation
precedes the commit; all source and cancellation checks finish before fixed-value
assignment. Failed or cancelled verification preserves prior historical metadata,
and repeated calls revalidate the source instead of bypassing checks with a cache.

`boundaryAtOrAfter` returns `variant<FrameKey,EndOfMedia>` under the same complete,
reliable-index requirements as the frame-only lookup. Raw rational request times
are compared exactly without applying O. An exact last-frame start returns that
frame. `(lastStart, verifiedEnd]` returns the one-past-last EOF tag, while a later
request is `InvalidArgument` with no implicit clipping. Missing final evidence
remains `TimestampUnreliable`. Before-first requests retain the existing ceil
behavior. `frameAtOrAfter` stays a frame-only query even after tail verification.

The public EndOfMedia/VideoEndEvidence DTO cannot install or replace evidence.
A copied DTO can be edited without changing the index; consuming saved boundaries
still requires source/revision validation. A new origin revision starts with an
empty index and must independently decode and audit its tail. This operation
does not change O, its reliability state, the timeline revision or FrameKeys. It
certifies only the selected video's supported final boundary, not audio tails,
complete timeline semantics, export eligibility or a stateful seek cursor.

`end_boundary_fixture.cpp` uses authored six-frame FFV1 pixels/payloads and
explicit raw EBML timing. The default positive case distinguishes a 1275 ms
explicit end from a 1240 ms duration hint. Missing/zero explicit duration still
produces 40 ms from the host FFmpeg; the test first observes that fallback and
then verifies refusal. Other actual files preserve nanosecond timing, laced
57/58-tick duration division, oversized duration exposure, earlier-frame overlap,
reversed/negative timestamps and the late-Cluster-Timestamp layout stress case.
The latter departs from recommended element order and exposes all-zero PTS on
the tested demuxer; it is not presented as a verified playback layout.

The standalone `tests/tools/end_boundary_inspector.cpp` links fixture code and
direct FFmpeg APIs without calling the production reader/index/native scanner.
Independent Debug and Release runs each checked 16 actual inputs, 96 decoded
frames, 1,004 assertions and 917,280 exact BGR pixel bytes, with unchanged coded
payloads and source files. A separate set of 21 native declaration probes uses
minimal structures; those probes are not playable video evidence. The registered
production program has its own ten groups/346 checks. Commands, raw observations
and source/log hashes are retained in the
[video-end record](../../docs/evidence/2026-12-09-p1-video-end.md).

## Complete presentation-audit contracts

`collectTimelineEvidenceSnapshot` provides a separate immutable
`CollectedTimelineEvidence` handle for a complete scan of all ordinary A/V
streams. Its current supported scope is finite Matroska with FFV1 video and
unlaced PCM S16LE, qualified zero-delay clocks and exact within-Block discard
semantics. No public report/DTO can construct that handle. The collector stores
native Block records in bounded fixed-size pages before starting independent
per-stream decoder scans; its native callback never reenters the borrowed FILE
through FFmpeg's AVIO cache.

Native packet position, actual TrackNumber, media type, payload extent, exact
raw PTS and discard operands must match each accepted packet. Each decoded
frame must then match exactly one such Block with consistent original and
best-effort PTS and time base. All ordinary streams must reach true demux EOF
and decoder drain, and every stored ordinary Block must have a decoded match.
An empty stream is established by complete EOF rather than metadata duration.
The selected video does not narrow this all-stream inventory.

The report keeps first presentation and minimum presentation separately. Only
when every stream is `Complete` or `EmptyAtEof`, with at least one valid
presentation, can it expose `commonMinimum`. Duplicate/reversed times remain
explicit issues; knowing the minimum does not make the timeline monotonic or
authorize time lookup, video-tail adoption or export. Missing/contradictory time,
unverified semantics and exhausted work budgets remain inspectable unresolved
reports. Source changes, cancellation, I/O, malformed input and actual decode
failures stay structured errors.

For PCM, a valid interval is
`[rawPTS + leading/rate, rawPTS + (decodedSamples - trailing)/rate)`.
The collector validates native, packet and manual-decoder skip fields, then
computes both endpoints exactly. Entirely discarded Blocks contribute no
presentation. `maximumAudioEnd` is the maximum of all valid exclusive ends,
which need not belong to the last physical Block. If an explicit PCM
BlockDuration exists, it must equal the complete decoded sample duration,
including samples subsequently discarded. A 96-sample/48-kHz Block therefore
requires 2 ms: contradictory 1/3 ms declarations stay unresolved even though
the decoder still returns all 96 samples. General priming, nonzero CodecDelay,
other codecs/containers, lacing and unverified initial padding remain outside
this scope.

`TimelineOrigin::revisedFromTimelineEvidence` rechecks source identity,
revision, complete ordinary-stream inventory and exact per-stream operands,
and can create `VerifiedPresentationMinimum` with basis
`CompletePresentations`. It requires a strictly newer revision even when the
numerical minimum is unchanged. `reopenWithAuditedOrigin` creates an independent
reader and empty index; old keys and verified tails are not inherited. Existing
historical objects remain unchanged. This state proves a minimum under the
stated evidence policy, not ordering, end-of-video or export eligibility.

Default native record limits are 1,000,000 Blocks and 64 MiB of explicitly
allocated pages, including capacity and links. The report permits up to 32
ordinary streams. Per-stream from-head scans share aggregate limits of
1,000,000 admitted packets, 4 GiB admitted payload bytes and 1,000,000 decoded
frames; other streams' packets count again in each independent scan. One
unadmitted packet/frame may be received to distinguish exact-capacity EOF from
exhaustion. A 256 MiB native-frame observation limit is checked after receive.
Probe work, native scanner limits, allocator overhead, report strings and
FFmpeg internal allocations are separately scoped; these limits do not bound
total I/O or process RSS.

`timeline_audit_fixture.cpp` reuses six complete all-key FFV1 coded pictures,
authors exact mono PCM markers, and wraps those unchanged payloads in finite
EBML with unusual TrackNumbers and one Block per Cluster. The standalone
`tests/tools/timeline_audit_inspector.cpp` independently walks the stored bytes
and uses direct FFmpeg APIs, without the production parser/collector/reader.
Final Debug and Release runs each checked 15 inputs, 198 decoded frames, 2,566
assertions, 859,950 BGR bytes and 10,368 PCM samples. Both compile/run pairs
exited zero with nine fixture/inspector inputs unchanged. A separate Python
`Fraction` oracle made 136 exact checks across both configurations with zero
differences. These independent counts are separate from registered production
CTest coverage. Final logs, command/source hashes and the exact arithmetic
script are in the [fixture archive map](../../docs/evidence/logs/p1-timeline-evidence-fixture-archives.json).

The Timestamp-after-BlockGroup pressure file has raw times that differ from
actual demux/decoded times; it is not a supported playback layout. Its observed
video sequence is `[0,75,150,225,300,0]`, while both PCM streams are zero. The
earlier video-end SimpleBlock fixture instead exposed all-zero video PTS; the
two observations are kept distinct. Positive exact-padding inputs establish
950.375 ms (`7603/8000` s) and 957.625 ms (`7661/8000` s) endpoints. In the
reversed audio example, the maximum valid end is 1201.625 ms (`9613/8000` s),
even though the final physical Block ends at 902 ms.

## Test programs

- `probe_tests.cpp` checks regular video selection and metadata, MP4/MKV,
  Chinese/space paths, nonzero PTS, invalid/missing input, rejected options and
  cancellation. It compares all input file bytes before and after probing.
- `decode_tests.cpp` checks authored display order/timestamps/pixels, retained
  immutable buffers, independent read sessions, exact decoded count, repeated
  EOF, cancellation, allocation-budget refusal, source mutation detection and
  read-only input preservation. On Windows an attempted source mutation may be
  prevented by native sharing instead of producing a later identity conflict;
  both branches verify that stale successful data is not accepted.
- `metadata_tests.cpp` compares original container/stream dictionaries with a
  separate direct demux probe and also checks independently authored values.
  It covers codec IDs/names, pixel format/depth, color and unknown tags, SAR,
  audio channel-layout uncertainty, dispositions, attachments, source path and
  native file identity/time, display matrix preservation, metadata ownership,
  explicit/default selection, and bounded metadata-copy failures. It does not
  infer a common timeline origin, speaker layout, missing duration or frame
  count. Invalid audio/subtitle/attachment/cover selections are rejected.
- `robustness_tests.cpp` checks zero, one-byte-insufficient and exact BGR output
  budgets for the 65×49 source (`0`, `9554`, `9555` bytes), finite-container
  truncations and same-size SimpleBlock damage. The exact BGR limit must not
  reject a valid raster merely because the decoder allocates private alignment
  padding; it remains a limit on returned BGR storage, not total process RAM.
  Invalid-container results remain errors rather than normal EOF, and every
  mutation test checks that production probing/decoding leaves source bytes
  unchanged. A valid unknown-size Segment is also accepted with an explicit
  scope/uncertainty diagnostic rather than a blanket completeness claim.
- `container_bounds_tests.cpp` checks declared MP4 box and finite EBML extents,
  Block track references and reserved flags, fixed/Xiph/EBML lacing arithmetic,
  valid identical recurring Tracks, unknown-size scope, work/storage budgets,
  cancellation and restoration of the borrowed read-only FILE position. Its
  byte fixtures include valid flag/VINT alternatives as well as malformed
  declarations. They do not authenticate opaque payloads or CRCs.
- `timeline_tests.cpp` checks common-origin candidates and revision ownership,
  exact subtraction with one rounding, raw timestamp-quality preservation,
  anomaly flags, adjacent half-open boundaries and distinct completion states.
  It exercises page/record budgets, failed-append atomicity, and forward/backward
  queries across three pages, including queries after further appends. Its
  existing six-stream media fixture confirms shared relative offsets of
  `0`, `100`, `500` and `750` ms for the two videos and two PCM tracks, independent
  of video selection. Constructed missing/reversed `FrameKey` cases remain
  explicitly metadata-only tests.
- `indexed_reader_tests.cpp` integrates the real sequential decoder with the
  bounded index. It checks CFR/VFR/B-frame, duplicate-PTS and negative-PTS
  recordings against original timestamps and independently authored pixels;
  tests explicit multi-video selection; and verifies that the index does not
  retain released pixel buffers. Replay is checked during a building scan and
  after EOF, budget failure or cancellation, with global frame-key alignment,
  source-snapshot conflicts, cancellation isolation and source-byte preservation.
  On Windows, native sharing may prevent the test-owned source mutation; that
  branch is reported explicitly rather than claiming the later Conflict path ran.
- `frame_locator_tests.cpp` checks exact rational raw-time ceil lookup on
  complete reliable indexes, including VFR, negative/zero timestamps, extreme
  cross-time-base comparisons, page crossings and incomplete/anomalous input.
  A request beyond the last frame start cannot infer EOF from a duration hint.
- `locate_tests.cpp` uses sixteen-picture FFV1 CFR/VFR and reordered MPEG4
  recordings with multiple GOPs. It checks authored timestamps and full pixels,
  nonzero-anchor local seeks, backwards/repeated requests, time-to-frame lookup,
  tentative decode budgets, exact fallback, independent cancellation, duplicate
  PTS and stale-source conflicts. Real missing/reversed FFV1 fixtures additionally
  verify all six authored pictures, original/best-effort fields, unavailable or
  unreliable index flags, unbridged boundaries, rejected time queries and exact
  global-frame replay. The original source bytes remain unchanged.
- `start_evidence_tests.cpp` checks raw PCM sample markers, fractional and whole
  skips, all-discarded true EOF, leading/trailing laced padding uncertainty,
  nanosecond-timebase reduction, complete ordinary-stream inventory independent
  of video selection, cover exclusion, FFV1/MPEG4 first display, partial work
  budgets, independent native-frame limits, unsupported codecs, initial-padding
  uncertainty, cancellation and malformed/missing input. Independent direct
  demux and manual/default CPU decode establish the fixture facts first.
- `origin_adoption_tests.cpp` checks opaque collection provenance, copy/move and
  display-copy isolation; strict revisions; complete A/V inventory independent
  of video selection; fresh indexes and old-key rejection; unchanged historical
  readers; partial/cancelled/budget failures; source/binding/inventory conflicts;
  all-empty and unsupported inputs; later-before-first timestamps; and absolute
  negative playback scope. It retains source bytes and unknown final boundaries.
- `timing_policy_tests.cpp` checks actual tiny CodecDelay, signed sub-sample and
  quantized DiscardPadding, exact 18-sample millisecond/nanosecond controls,
  uint32 narrowing stress, unknown-size observation-versus-adoption behavior,
  finite boundary errors, cancellation, header-budget exhaustion and borrowed
  FILE-position restoration against independent raw and FFmpeg observations.

- `end_boundary_tests.cpp` checks explicit final duration and native provenance;
  exact ceil frame/EOF distinction; VFR and nanosecond arithmetic; positive
  inferred-duration refusal; lacing, duration overflow and earlier overlap;
  late Cluster Timestamp, reversed/negative raw timing; incomplete/failed scans
  and cancellation; changed sources with or without prior evidence; new-revision
  isolation and public DTO copy isolation; unsupported codecs/multiple video
  tracks; borrowed FILE position and visitor/cancellation error propagation.
- `timeline_evidence_tests.cpp` exercises complete all-stream native/packet/frame
  correspondence, later minima and retained ordering issues, exact PCM valid
  intervals and whole-Block duration consistency, actual empty/all-discarded
  streams, missing video-tail duration, immutable collection/adoption/reopening,
  strict revision/source isolation, exact work limits and unsupported/unknown
  inputs. Independent fixture observations establish the source facts first.

### Targeted verification snapshot

The complete-presentation Linux GCC matrix on 2026-12-09 retained the following
program counts and added the timeline-evidence program; earlier counts remain in
their historical checkpoints:

| Program | Groups passed | Runtime checks |
|---|---:|---:|
| `timeline_tests.cpp` | 8 | 147 |
| `indexed_reader_tests.cpp` | 10 | 755 |
| `frame_locator_tests.cpp` | 8 | 181 |
| `locate_tests.cpp` | 9 | 491 |
| `start_evidence_tests.cpp` | 12 | 1,156 |
| `origin_adoption_tests.cpp` | 8 | 86 |
| `timing_policy_tests.cpp` | 8 | 276 |
| `end_boundary_tests.cpp` | 10 | 346 |
| `timeline_evidence_tests.cpp` | 10 | 346 |

The current complete-presentation run passed Debug CTest **18/18**, Release
CTest **18/18**, and ASan/UBSan CTest **16/16** (two core and fourteen media
programs; bootstrap and dependency smoke disabled for sanitizer). All nine final
configure/build/ctest commands exited zero and 75 source/build inputs remained
unchanged. The new timeline-evidence program passed ten groups/346 checks in
all three configurations, with all earlier programs regressed. Its count happens
to equal the separate video-end program's ten/346; these are distinct tests.
LeakSanitizer was disabled and third-party shared libraries were not
reinstrumented. The [complete-presentation evidence](../../docs/evidence/2026-12-09-p1-timeline-evidence.md)
retains the actual commands, logs, source snapshot and scoped conclusions.

The previous video-end integration run passed Debug CTest **17/17**, Release CTest
**17/17**, and ASan/UBSan CTest **15/15** (two core and thirteen media programs;
bootstrap and dependency smoke disabled for sanitizer). All nine final
configure/build/ctest commands exited zero and 69 source/build inputs remained
unchanged. The new ten-group/346-check program and all existing regressions
passed in all three configurations. The initial targeted build encountered a
range-loop-construct warning in the new test; using `const auto&` fixed the test
without disabling Werror. This was not a regression comparison against old
production code. LeakSanitizer was disabled, and third-party shared libraries
were not reinstrumented. The complete result is in the
[video-end evidence](../../docs/evidence/2026-12-09-p1-video-end.md).

The previous origin-adoption integration run passed Debug CTest **16/16**, Release CTest
**16/16**, and ASan/UBSan CTest **14/14** (two core and twelve media programs, with
bootstrap and dependency-smoke programs disabled for that sanitizer run).
All nine configure/build/ctest commands exited zero; 65 source/build inputs were
unchanged across final verification. Both new programs and the existing location,
start-evidence and other regressions passed in all three configurations. LeakSanitizer was disabled;
the host's third-party shared libraries were not rebuilt with instrumentation.
The run configuration, input snapshot and coverage limits are recorded in the
[origin-adoption record](../../docs/evidence/2026-12-08-p1-origin-adoption.md).
The previous 14/14, 14/14 and 12/12 run remains in the
[start-evidence record](../../docs/evidence/2026-12-08-p1-media-start-evidence.md),
and the 13/13, 13/13 and 11/11 run remains in the
[historical location evidence](../../docs/evidence/2026-12-08-p1-media-locate.md).

All registered media CTest programs link the actual `acgv_media` implementation; the media integration
programs also exercise the real FFmpeg libraries.
They use runtime checks in Debug and Release. Local Linux results remain
supplemental evidence; Windows Unicode paths and native sharing still require
an actual Windows 11 run. A stateful preview cursor, presentation auditing
beyond the stated finite Matroska FFV1/PCM scope, broader native-clock and audio
priming/CodecDelay/tail evidence, video-end
qualification beyond the current finite FFV1 scope, and long-recording seek
performance remain further work.
P1-T05-S04 is now `DONE` for its scoped host engineering contract; the project's
engineering subtask count is 11 DONE and 5 BLOCKED. The parent task and Windows
11 platform gate still require actual native evidence. Unsupported combinations
remain explicit, and no complete AT/OP acceptance is promoted.

The 2026-12-09 host restoration recovered commit `55127bc` from Git and
verified its isolated Debug baseline at 16/16 before the new implementation
matrix. The fixed 18-package dependency manifest still matches; GCC 14.2,
CMake 4.5.1 and the FFmpeg/OpenCV versions are retained. The restored Ninja is
1.13.0.git.kitware.jobserver-pipe-1 rather than the historical 1.13.2. Restoration
results and new implementation results are separate evidence.

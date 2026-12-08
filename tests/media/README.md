# Synthetic media integration tests

These tests generate small recordings directly with the FFmpeg C API. They do
not invoke `ffmpeg.exe`, download media, or read the user's recordings. Each CTest
integration run creates an isolated temporary directory and removes only that
directory on exit. The separate adversarial-timeline inspector deliberately
preserves its new output directory and observation log for review.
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
record capacity and page linkage, with a separate record-count limit. It does
not include the index object, allocator bookkeeping or caller-owned pixels and
is not a process-RAM promise. Zero capacity can hold an empty index; a frame is
returned only after its metadata has been accepted. Validation or allocation
failure preserves the accepted prefix and its existing boundaries.

Raw original/best-effort PTS and producer quality remain unchanged in the index;
additional reliability status and issue flags record anomalies. An interior
half-open interval ends only at the immediately following reliable, strictly
later display start. Missing or unreliable frames are not bridged. A normal
drained EOF marks the scan `Complete`, while the final frame's end remains
unknown; a duration hint is not promoted to a trusted final boundary.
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
global minimum in the presence of later reversed timestamps. Existing origins
remain `Unknown`/`Provisional`; final-frame end boundaries remain unknown.

Work budgets aggregate the explicit packet/byte/frame loop across all scans,
including packets from other streams. They exclude InputSession opening,
container checks and FFmpeg stream-info probing. The independent
`maxDecodedFrameBytes` observes one returned AVFrame's `buf`/`extended_buf` sizes
after receive; it does not reuse the packed-BGR output budget or prevent FFmpeg
allocation. Neither budget claims to bound all I/O, internal decoder memory or
process RSS. Exhaustion keeps partial evidence without a common candidate;
cancellation, changed sources and actual I/O/decode failure remain errors.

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

### Targeted verification snapshot

The targeted Linux GCC Debug harness runs on 2026-12-08 produced these results:

| Program | Groups passed | Runtime checks |
|---|---:|---:|
| `timeline_tests.cpp` | 8 | 147 |
| `indexed_reader_tests.cpp` | 10 | 755 |
| `frame_locator_tests.cpp` | 8 | 181 |
| `locate_tests.cpp` | 9 | 491 |
| `start_evidence_tests.cpp` | 12 | 1,156 |

The subsequent start-evidence integration run passed Debug CTest **14/14**, Release CTest
**14/14**, and ASan/UBSan CTest **12/12** (two core and ten media programs, with
bootstrap and dependency-smoke programs disabled for that sanitizer run).
All nine configure/build/ctest commands exited zero; 59 source/build inputs were
unchanged across final verification. The location, start-evidence and frame-locator
counts above passed in all three configurations. LeakSanitizer was disabled;
the host's third-party shared libraries were not rebuilt with instrumentation.
The run configuration, input snapshot and coverage limits are recorded in the
[start-evidence record](../../docs/evidence/2026-12-08-p1-media-start-evidence.md).
The previous 13/13, 13/13 and 11/11 run remains in the
[historical location evidence](../../docs/evidence/2026-12-08-p1-media-locate.md).

All registered media CTest programs link the actual `acgv_media` implementation; the media integration
programs also exercise the real FFmpeg libraries.
They use runtime checks in Debug and Release. Local Linux results remain
supplemental evidence; Windows Unicode paths and native sharing still require
an actual Windows 11 run. A stateful preview cursor, verified common-origin
selection/revision, broader audio priming/CodecDelay/tail evidence, trusted
final-frame boundaries and long-recording seek performance remain further work.
P1-T05-S04 remains `IN_PROGRESS`; the project's engineering subtask count remains
10 DONE, 5 BLOCKED and 1 IN_PROGRESS, without promoting complete AT/OP acceptance.

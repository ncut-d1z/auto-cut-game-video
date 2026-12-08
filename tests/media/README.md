# Synthetic media integration tests

These tests generate small recordings directly with the FFmpeg C API. They do
not invoke `ffmpeg.exe`, download media, or read the user's recordings. Every run
creates an isolated temporary directory and removes only that directory on exit.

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

The generator defines each frame's timestamps and pixels before encoding.
Expected stream ticks account only for the muxer's time-base choice; they are
never obtained from the production reader. FFV1 output is lossless. The MPEG4
tolerance is declared above before execution and covers lossy coding and integer
range conversion; it is not an output-quality acceptance threshold.

The positive fixtures explicitly use BT.709 SDR primaries and transfer. Their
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
HDR, high bit depth, rotations, cropped display rasters, audio decoding or export.

The multistream generator uses Matroska's `default_mode=passthrough` so the muxer
cannot invent default dispositions. It exercises a default second video, two
default videos, and no default videos. Independent demux checks those cases
before production selection is tested. PCM channel counts and metadata are
preserved, while the actual Matroska PCM speaker order remains unspecified;
the test rejects a fabricated mono/stereo speaker mask. FFmpeg may report an
unknown-codec diagnostic for the intentional plain-text attachment, and an
unspecified timescale for MP4 cover art. These diagnostics are retained in the
test log; the authored attachment and cover must still be present and checked.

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

All programs link the actual `acgv_media` implementation and FFmpeg libraries.
They use runtime checks in Debug and Release. Local Linux results remain
supplemental evidence; Windows Unicode paths and native sharing still require
an actual Windows 11 run. Seek/indexing, multi-stream origin and final-frame
boundaries remain separate P1-T05 work.

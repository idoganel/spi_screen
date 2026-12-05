# Asset packs (A1)

Current persistence and reviewer commands are in [P2 flash persistence](#p2-flash-persistence).
Long videos on the external flash (streaming playback, UART upload, the VIDEO length limit
change and the PSRAM capacity now 1 MiB smaller) are in
[X2](#x2-external-flash-packs-uart-upload-and-streaming-playback).
Older A2/A3/P1 measurements below use `src=flash` for today's `src=builtin`.

An offline, allocation-free decoder and a PC encoder for panel video and LVGL
images. No filesystem, OS, LVGL types, or memory allocation is used in `assets/`.
The one external decode symbol is `LZ4_decompress_safe`. The immutable pack stays
owned by its caller. Only use entry/block views returned from a successfully
opened pack; do not construct unvalidated views or modify the backing bytes.

## Binary format, versions 1 and 2

A5 adds optional AUDIO entries in version 2; all version-1 pixel layouts remain
unchanged and both versions are readable. See [audio.md](audio.md) for the full
audio block layout, suffix linkage, converter options, scheduler and measurements.
Pixel-only encodes still emit version 1; appending audio upgrades to version 2.

All integers are unsigned little-endian; offsets count bytes, not C structs.
There is no alignment padding. Header, manifest, entry regions and each entry's
payload blocks are contiguous in manifest/frame/band order. Canonical offsets
prevent aliasing, overlaps, holes and trailing data. No native pointers or LVGL
image headers are serialized. Entry names are the string IDs used by the CLI.

Header (32 bytes):

| Offset | Bytes | Field |
|---:|---:|---|
| 0 | 8 | ASCII `SPASSET1` |
| 8 | 4 | Format version = 1 or 2 |
| 12 | 4 | Exact total pack bytes |
| 16 | 4 | Entry count, 1..256 |
| 20 | 4 | Manifest record size = 80 |
| 24 | 4 | Manifest offset = 32 |
| 28 | 4 | Whole-pack CRC32, treating these four bytes as zero |

Manifest record (80 bytes per entry):

| Offset | Bytes | Field |
|---:|---:|---|
| 0 | 32 | ID/name: 1..31 ASCII letters, digits, `_`, `-`, NUL then zero padding; unique |
| 32 | 4 | Type: VIDEO=1, ANIM=2, IMAGE=3, AUDIO=4 (v2) |
| 36 | 4 | Width in pixels; AUDIO sample rate 22050/44100 |
| 40 | 4 | Height in pixels; AUDIO channels 1/2 |
| 44 | 4 | Frame count |
| 48 | 4 | FPS numerator |
| 52 | 4 | FPS denominator |
| 56 | 4 | Format: wire RGB565=1, native RGB565=2, RGB565A8=3, PCM16=4, IMA16=5 |
| 60 | 4 | Flags, zero in version 1; unknown flags rejected |
| 64 | 4 | Entry region offset, relative to start of pack |
| 68 | 4 | Entry region bytes, including its block table |
| 72 | 4 | CRC32 of the entire entry region |
| 76 | 4 | Content version, nonzero; encoder defaults to 1 (`--version`) |

CRC32 is IEEE reflected polynomial `0xedb88320`, initial/final XOR `0xffffffff`
(`123456789` -> `cbf43926`). Both header/manifest and payload are protected by
the whole-pack CRC. CRC detects corruption; it does not authenticate a sender.

Each entry starts with `frames * blocks_per_frame` block descriptors (12 bytes
each), followed by the payloads. Descriptors are frame-major then band-major:

| Offset | Bytes | Field |
|---:|---:|---|
| 0 | 4 | Codec: SKIP=0, LZ4=1, RAW=2; AUDIO also ADPCM=3 |
| 4 | 4 | Stored payload bytes (zero for SKIP) |
| 8 | 4 | Payload offset relative to entry region, including the table |

Every descriptor points to the next byte after preceding payloads, including
SKIP descriptors. RAW length must exactly equal the known decoded size. LZ4 is
an independent raw LZ4 block, without dictionary or frame header; its stored
size must be nonzero and smaller than RAW. No compression chaining is used.
`LZ4_decompress_safe` receives the exact expected output length, and decoding
must return exactly that length. Invalid compressed streams return
`ASSET_ERR_DECODE`; opening validates metadata/CRCs without decompressing every
block. Other errors distinguish arguments, header, bounds, CRC, entry and block
metadata. Failed opening clears the output view.

Limits bound CPU work as well as address arithmetic: pack <=256 MiB, dimensions
1..240, general frame count 1..18000, FPS numerator 1..120000, denominator
1..10000, ratio <=120 FPS. VIDEO additionally requires 240x240 and <=30 FPS;
since X2 it has no duration cap of its own (it was <=150 frames / 5 s, a PSRAM
budget guess), so a VIDEO may run to the general 18,000 frames (10 min at 30 FPS).
IMAGE has exactly one frame. The converter accepts
integer FPS; rational rates are representable in the format. These are format
limits; the device must impose its own storage budget before receiving a pack
(each source has its own, see [X2](#x2-external-flash-packs-uart-upload-and-streaming-playback)).
AUDIO entries keep their <=150 frames / 5 s limit, and an AUDIO entry must match its
video's frame count, so a long VIDEO cannot carry audio.

## Pixels and SKIP

VIDEO uses eight bands per frame: seven 240x34 bands (16,320 decoded bytes each)
and one 240x2 band (960 bytes). Row-major RGB565 pixels are stored **high byte
first**, ready for ST7789 8-bit DMA from DTCM, with no swap after decode. For
example, solid red `0xf800` is bytes `f8 00`. A2 can call
`asset_video_begin`, then `asset_video_next` for each band. The iterator advances
only after success. Its `frame == entry.frames` means EOF; another call returns
an argument error. The caller supplies at least 16,320 bytes.

SKIP means identical to the same band in the previous frame. The first frame
cannot SKIP. It means **leave that panel rectangle alone**: the shared scratch
buffer contains some other band's pixels and must not be sent. Rewinding or
looping starts with the independent first frame, which redraws every band.
Random video seeks require replaying from frame zero to reconstruct the panel.
The simulator does this for `--dump-frame`; its full host panel buffer is not a
target memory requirement.

ANIM and IMAGE use one block per frame. Opaque RGB565 stores little-endian
halfwords (`00 f8` for red). RGB565A8 stores the entire native RGB565 color plane
first, then an 8-bit straight (not premultiplied) alpha plane; color stride is
`width*2`, alpha stride is `width`. Decoded size is `width*height*2` or `*3`.
No per-row padding is needed. SKIP refers to the entire prior frame. With
`asset_anim_begin` / `asset_anim_decode`, sequential SKIP on the same retained
buffer is O(1). Random access scans backward over SKIPs, then decodes just the
nearest non-SKIP frame, since non-SKIP blocks are independent. A different
destination buffer also forces reconstruction. Do not modify the retained
buffer between calls, and reinitialize the decoder when changing entries.

The simulator's animation path uses `lv_image` and a persistent `lv_image_dsc_t`
pointing at the decoded buffer. `cf` is RGB565/RGB565A8, `stride=width*2`, data
size includes alpha, and the image is centered over the fan screen's `0x101b27`
background. Updating pixels and invalidating the widget happens under the LVGL
lock. Refresh completes before the buffer is reused. A2 can use the same layout
with a DMEM frame buffer; image rendering copies/blends it into the draw bands.
VIDEO window playback presents decoded panel pixels through a native GDI window
and bypasses LVGL widgets. Both paths advance at the entry FPS and loop.

## Build and converter

Shared `config/lv_conf.h` enables `LV_USE_LZ4=1`, `LV_USE_LZ4_INTERNAL=1`,
`LV_USE_IMAGE=1`, and `LV_DRAW_SW_SUPPORT_RGB565A8=1`. LZ4 is compiled **once as
part of LVGL**, using its existing CMake source list and firmware source glob.
The bundled LZ4 uses LVGL's memory-copy helpers; pack code itself includes only
standard C and asset headers. Nothing in vendored LVGL is changed. The firmware
rebuild compiles this same bundled `lz4.c`; A2 should link it rather than add a
second LZ4 object. The PC encoder uses `LZ4_compress_fast` and selects RAW unless
compression strictly shrinks a block, after testing SKIP on converted pixels.

```powershell
powershell -ExecutionPolicy Bypass -File scripts/check.ps1 -Clean
python -B tools/assetpack.py build build/pack.bin --exe build/host/Debug/assetpack.exe --video intro clip.mp4 --seconds 5 --fps 30 --anim spinner spin.gif --size 96 --alpha --image logo logo.png --size 96
```

Options after an entry apply to that entry only: `--seconds`, `--fps`, `--size`
(square ANIM/IMAGE, VIDEO always 240), `--alpha`, `--dither 0|1`, `--accel
1..65537`, and `--version`. Defaults are 30 FPS, 96px, 5s VIDEO, 1.5s ANIM,
no alpha, no dithering, acceleration 1, content version 1. IMAGE always emits
one frame. ffmpeg scales to cover the square, center crops and resamples FPS;
MP4, GIF, PNG and ffmpeg image-sequence patterns such as `frame%03d.png` work.
`--ffmpeg` selects another local executable. Without `--exe`, Release then Debug
are searched under `build/host`. Python uses only its standard library.

The wrapper streams RGB24/RGBA to the C encoder (no temporary raw movies),
builds beside the destination in a temporary directory, and replaces the output
only after all entries succeed. The lower-level tool supports file or binary
stdin and `--append` to an existing valid pack. Duplicate names are rejected;
to replace an entry, rebuild the pack. Example with file input:

```powershell
ffmpeg -v error -f lavfi -i "testsrc2=size=240x240:rate=30:duration=1" -pix_fmt rgb24 -f rawvideo -y build/input.rgb
build/host/Debug/assetpack.exe add build/raw.bin --id demo --type video --width 240 --height 240 --fps 30 --input build/input.rgb --dither 0 --accel 1
build/host/Debug/assetpack.exe info build/raw.bin
```

`--rgba` selects four input channels; `--alpha` retains alpha and requires RGBA
and ANIM/IMAGE. Without alpha, the fourth channel is dropped. Avoid a PowerShell
text pipeline for raw bytes; the Python wrapper provides a binary pipe. The C
tool buffers compressed output and one previous/converted raw frame in host
memory. Its direct output write is not power-fail atomic; use the wrapper to
preserve an existing pack during conversion failures.

## Generated content and measurements

```powershell
python -B tools/assetpack.py testpack build/assets-test.bin --exe build/host/Debug/assetpack.exe
build/host/Debug/assetpack.exe info build/assets-test.bin
build/host/Debug/spi_sim.exe --pack build/assets-test.bin --bench-play v_motion
build/host/Debug/spi_sim.exe --pack build/assets-test.bin --play a_icon --dump-frame 15 build/a-icon-15.bmp
```

`testpack` uses only ffmpeg lavfi: `testsrc2` (v_motion, 5s/150 frames), an orange
24px moving square on a static background (v_sparse, 5s/150 frames), a rotating
translucent half-disc made with `geq` (a_icon, 96px, 1.5s/45 frames), and SMPTE
bars (i_logo, 96px still). All use 30 FPS. `--short` uses 0.2s clips for CTest.
Generated packs and dumps belong under `build/` and are not checked in.

Measured results are recorded below after generating and playing the standard
test pack. MB means decimal 1,000,000 bytes. Packed entry bytes include its block
table; compressed frame bytes in `info`/bench count payload only. Ratio is
packed/raw (lower is better); SKIP counts blocks, not pixels.

2026-11-17, MSVC 19.51 Win32 **Debug**, bundled LZ4, acceleration 1, dithering
off, ffmpeg 2025-10-19. Timing is one host run (startup and CRC excluded); no
board was used. Logs are `build/assets-info.txt` and `build/bench-*.txt`.

| Entry | Frames | Raw MB | Packed MB | Packed/raw | SKIP % | Host decode us/frame, avg | Projected board FPS* |
|---|---:|---:|---:|---:|---:|---:|---:|
| v_motion | 150 | 17.280000 | 1.387790 | 0.0803 | 15.25 | 329.85 | 42.09 |
| v_sparse | 150 | 17.280000 | 0.042673 | 0.0025 | 75.17 | 75.31 | 138.61 |
| a_icon | 45 | 1.244160 | 0.033565 | 0.0270 | 0.00 | 93.62 | 243.06 |
| i_logo | 1 | 0.018432 | 0.000218 | 0.0118 | 0.00 | 49.40 | 243.06 |

| Entry | Decode us min / max | Compressed bytes/frame avg / max |
|---|---:|---:|
| v_motion | 247.20 / 404.10 | 9155.93 / 10577 |
| v_sparse | 0.30 / 370.80 | 188.49 / 574 |
| a_icon | 83.20 / 111.60 | 733.89 / 867 |
| i_logo | 49.40 / 49.40 | 206.00 / 206 |

Total pack: **1,464,598 B**, including 352 B of header/manifest =1.397 MiB,
**17.46% of 8 MiB PSRAM**. The original decoded sequences total 35.823 MB and
do not fit PSRAM together; frames are decoded on demand. A single 5s/30 FPS
incompressible VIDEO could approach 17.295 MB including tables, exceeding
PSRAM. `testsrc2` is high motion but its flat regions still compress well; it
is not an entropy worst case. The pseudorandom unit fixture exercises RAW.

**Dithering stays off by default.** Comparing frame 60 at native 240px in
`build/v-motion-60.bmp` and `build/v-motion-60-dither.bmp` showed no material
visual improvement on this test source. The ordered 4x4 pattern increased the
full test pack from 1,464,598 B to **2,134,744 B (+45.76%)** =2.036 MiB / 25.45%
of PSRAM. Motion payload rose from 1,387,790 to 2,007,643 B and its host decode
average rose from 329.85 to 424.81 us; SKIP and projected wire throughput stayed
the same. Dithering is still available per entry for footage where gradients
benefit. The decision is based on these fixtures, not every possible video.

Verified dumps: `build/v-motion-60.bmp`, `build/v-motion-60-dither.bmp`,
`build/v-sparse-90.bmp`, `build/a-icon-15.bmp`, `build/i-logo.bmp`. The animation
dump shows its translucent cyan shape blended over the dark background.

The projection uses, for every frame, `max(host_decode_us, non_skip_wire_bytes /
4.48)` microseconds and reports `frames*1e6/sum`. The starred FPS column assumes ideal overlap and
uses host decode as an optimistic placeholder for a board estimate. **Host
decode microseconds do not equal M33 decode microseconds.** It excludes parsing,
CRC, file IO, allocation, SPI command/DMA setup and, for ANIM, LVGL drawing. ANIM
wire bytes assume its entire bounding rectangle when changed; actual LVGL dirty
areas and underlying scene redraw can differ. Reported throughput is not capped
to source FPS; actual playback remains 30 FPS. A2 needs measured M33 decode and
PSRAM-input timings before this becomes a board performance prediction.

## Tests and A2 handoff

`scripts/check.ps1` runs the new CTests through the existing CTest invocation;
the script needs no special-case changes. Unit tests independently check native
and wire RGB565 conversion, alpha plane order, bit-exact encode/decode, SKIP
without overwriting video scratch, random animation seeks, RAW fallback on
pseudorandom pixels, CRC vectors, append preservation, every truncation length,
oversized input and a table of re-signed invalid headers/entries/blocks. A
re-signed corrupt LZ4 payload passes metadata validation then fails safe decode.
The ffmpeg test builds a short pack, runs `info`, benches and dumps every entry,
checks alpha against the dark background, verifies changed frames, and rejects
missing IDs/out-of-range frame numbers. If ffmpeg is absent it prints a clear
SKIP; unit tests still run. The integration test has a 15s CTest timeout.

A2 should retain the full validated pack in PSRAM (or memory-mapped asset flash)
and read compressed input **with the CPU**. Host DMA must never read that
memory. Decode VIDEO into the existing DTCM band pair and send high-byte-first
data with 8-bit SPI frames; wait for the prior DMA before reusing a band.
No full-frame framebuffer is required on target. The decoder allocates nothing;
LZ4 decoding needs no compression dictionary or 16 KiB compressor context.
The host-only compressor must never be called on the firmware task stack.

For ANIM, reserve a persistent DMEM buffer outside LVGL's 64 KiB heap: 96x96
RGB565 =18,432 B, RGB565A8 =27,648 B; 120x120 alpha =43,200 B. One buffer works
when decode occurs after the prior LVGL render/flush completes. Overlapping
decode and draw requires two buffers or explicit ownership; memory cost then
doubles. Keep the descriptor alive as long as the widget. Verify input/output
memory speed, safe-decoder stack depth and both native/swapped LVGL draw modes
on target. Current firmware leaves 11,751 DTCM bytes; reuse its existing bands.

Historical A1 proposal (superseded for A3 by the owner's PSRAM-only decision):
for future persistent storage, use **two whole-pack slots** with a separate commit
record containing generation, pack length and pack CRC. Write the inactive
slot, validate it with `asset_pack_open`, then commit its record last; boot
selects the newest fully validated committed generation and retains the other
as fallback. Slot envelopes/flash addresses, erase-sector sizing, generation
wrap and record atomicity belong to A3; they are not bytes in this transferable
pack. Stage downloads in PSRAM and stop the radio before flash writes, as the
existing chip limit requires. A 1.46 MB test pack alone exceeds half of the old
~1.4 MiB asset region, so A/B flash capacity needs a deliberate layout decision;
do not assume both slots fit that old region. PSRAM capacity is not flash
capacity. No new silicon workaround was discovered in A1.

A1 requires no board access. In A2, compare decoded red/green/blue and alpha
fixtures on the panel, confirm no alternate-word corruption, then play each
video for 150 frames: unchanged bands must stay intact, the moving square must
not leave trails, and loop frame zero must restore the entire panel. Capture
on-board min/avg/max CPU decode times with PSRAM input, DMA wait time and missed
33.33ms deadlines using counters printed on request. The design's open question
is whether decode plus memory reads fit that budget; the host cannot answer it.

## Reviewer check: detailed full-motion content (2026-11-17)

The lavfi test pattern (`v_motion`, 8% packed/raw) is mostly flat colour and
flatters LZ4. A detailed full-motion clip (`ffmpeg -f lavfi -i
mandelbrot=s=480x480:rate=30 -t 5`, scaled to 240x240, 30 FPS) gives:

| Entry | Frames | Raw MB | Packed MB | Packed/raw | SKIP % | Avg compressed/frame | Host decode µs/frame |
|---|---:|---:|---:|---:|---:|---:|---:|
| mandel | 150 | 17.28 | **10.96** | 0.634 | 0 | 72,964 B | 1,359 |

So **5 s at 30 FPS of camera-like content does not fit the 8 MiB PSRAM with
LZ4** (and would need ~2.2 MB/s of PSRAM reads during playback). LZ4 suits
UI animations, motion graphics and screen-recorded content; natural video
needs a shorter clip, lower FPS (15 FPS → ~5.5 MB) or a different codec
(e.g. MJPEG via `LV_USE_TJPGD`). A2/A4 should measure this clip on the board.

## 16 MB built-in clip

From the worktree root in PowerShell, pack the first four seconds of the
owner's local `new_vid.mp4`, then embed the pack in both demo versions:

```powershell
python -B tools/assetpack.py build build/vf1/newvid-4s.bin --video v_new new_vid.mp4 --seconds 4 --fps 30 --size 240
& ./scripts/build-16mb-demo.ps1 -Versions 0.5.0.0,0.6.0.0 -MakeVariables CC35_DEMO=1 -AssetPack build/vf1/newvid-4s.bin -IncludeFirstUpdate
```

Run the second line directly in PowerShell or through `powershell -Command`
so `-Versions` receives an array. `-AssetPack` passes `ASSET_PACK` to both
builds. `-IncludeFirstUpdate` writes `build/mb16/update-0.5.0.0.siv` for
boards running an older image, alongside `update-0.6.0.0.siv`.

The owner's 3,038,511 B pack contains 120 frames at 240×240 and 30 fps,
plus `v_new_audio` at 44.1 kHz stereo. `tools/embed_assets.py` accepts packs
from 32 to **3,117,056 B**. The 16 MB layout in `tools/mb16_layout.py` allows
**6,750,228 signed bytes per app slot**, with the build audit requiring at
least 64 KiB of headroom. The added bytes make every update carrying the clip
larger and take longer to transfer during installation. Keep the owner media
and its generated pack local.

In the [demo panel](demo-gui.md#controls), **Clip from: Flash** selects the
built-in pack (`ASSET SRC flash`, then `ASSET LIST` reports `src=builtin`).
The CPU decodes the clip and its own audio from XIP flash into DMA-safe buffers.

## A2 board playback (offline implemented; board measurements pending)

Build the host tools with `scripts/check.ps1 -Clean`, then build/sign with
`scripts/build-fw.ps1 -Clean`. The wrapper generates `build/assets-test.bin`
when absent, using the locally built `assetpack.exe` and local ffmpeg. Make
accepts `ASSET_PACK=<path>`; relative paths are relative to this worktree root.
The pack is a 32-byte-aligned read-only `.incbin` blob in XIP flash. The link
and signed-image audit reject app-slot overflow. No generated pack is committed.

At COM17, 115200 8N1, run:

```text
ASSET SRC flash
ASSET LIST
ASSET PLAY v_motion
ASSET PLAY v_sparse 2
ASSET COPY
ASSET SRC psram
ASSET LIST
ASSET PLAY v_motion
ASSET PLAY v_sparse 2
ASSET ANIM a_icon
LV SCENE assets
LV BENCH 5
LV STATS
ASSET SRC flash
LV BENCH 5
```

`LIST` prints source, pack bytes/count, PSRAM base/capacity/validity and each
entry's ID/type/dimensions/frames/rational FPS/format/version, packed/raw and
payload bytes, SKIP/LZ4/RAW block counts. IDs retain their case. Verbs and
`LV SCENE` are case-insensitive; use `flash`/`psram` as shown. COPY measures
CPU copy time and decimal MB/s separately from subsequent pack validation.
COPY does not select PSRAM. A PSRAM source is refused until a validated COPY
or LOAD exists. The asset screen is recreated when its source/selection changes.

PLAY pauses/drains LVGL through F2's request/reply barrier and exclusively
claims its existing two DTCM bands. For each non-SKIP band, the CPU decodes into
the free band while the previous band's 8-bit DMA is in flight, waits before
setting the next rectangle, then submits wire-order pixels. SKIP does no
pixel decode and no window/SPI transfer. The final DMA always drains, including
error exits. Every loop restarts at independent frame zero. Playback restores
the prior LVGL pause state and invalidates its screen when it resumes.

The 64-bit elapsed clock accumulates unsigned short cycle differences, safely
crossing CYCCNT wrap during long loops. Rational microsecond frame deadlines
include the final frame's hold; playback cannot run ahead of its source FPS.
A frame finishing after its deadline increments `late` and proceeds immediately.
Late frames are retained to preserve VIDEO SKIP dependencies. No output or
allocation occurs in VIDEO frame paths. PLAY's end record is shaped as:

```text
ASSET PLAY v_motion src=psram frames=150 target_fps=30/1 achieved_fps=... late=... decode_us_avg=... decode_us_max=... spi_wait_us/frame=... decoded_bytes/frame=... sent_bytes/frame=... compressed_bytes/frame=... elapsed_us=... errors=0 ... over33=... periods=... over50=... gap_us_min=... gap_us_avg=... gap_us_p50=... gap_us_p95=... gap_us_p99=... gap_us_max=... gap_us_sd=... over66=... gap_sq_overflow=0 play_t_ms=.../... held_ms=...
```

`late` counts frames that finished after their cumulative 30 fps deadline,
by any amount. The player catches up, so `achieved_fps` can stay at 30.
`over50` counts dropped frames: frame periods over 50 ms, where the previous
frame was shown for two slots. `over33` is informational
([SYS fields](hardware-profile.md)).

`periods` is the number of completion gaps, excluding the first frame
without a previous completion. Min, mean, max and population SD use
the sampled gaps. Mean and SD round down to integer µs. Percentiles use
nearest rank and report the inclusive upper edge of a 256 µs bin,
clipped to the observed maximum. Bins cover 16,384–81,919 µs. Lower
samples share one bin and a percentile landing above the range reports
the play maximum. This resolves 33 ms from 34 ms without a division in
the update path. `over66` counts gaps strictly above 66,667 µs.
`gap_sq_overflow=1` means the sum of squares saturated and SD is
unavailable. `play_t_ms` gives start/end on the `SYS t` clock. `held_ms` sums
full frame periods strictly above 100 ms and converts the sum to milliseconds.
`ASSET AV` appends the same fields. Both players measure periods across loop
boundaries using RTC `TIME1U`. A zero-period play reports zero gap statistics.

### Benchmark a section of a local clip

```powershell
python -B tools/assetpack.py build build/real-clip.bin --video real_clip C:/path/to/local-video.mp4 --start 12.5 --seconds 5 --fps 30 --no-audio
```

FFmpeg seeks to 12.5 s before encoding and takes up to five seconds.
Without `--no-audio`, extraction seeks to the same time on the source
audio. For the default Wi-Fi + X2 product, keep the complete pack at
or below **7,007,104 B** (**6,482,816 B** with the benchmark timeline).
The encoder prints its size. Shorten the
selection if it exceeds the board's `ASSET LIST` capacity. Use
`--pack build/real-clip.bin --clip real_clip` with the benchmark.

Decode timing covers non-SKIP decoder calls, including block lookup and CPU
reads; SPI wait counts blocking completion waits separately. Command/DMA setup
and pacing remain in elapsed time. Decode and wire overlap, so their times
must not be added to predict FPS. Reported byte counts are frame averages.
On an error, counts include attempted work in the failed frame; discard that
run. Prefetch is not enabled: there is no board evidence yet that a staging
copy helps. If XIP/PSRAM LZ4 is too slow, compare a CPU staging pass on the board
before retaining any such extra RAM/pass. Host times cannot choose it.

The shared `ui/ui_assets.c` takes a decoded-frame provider without asset, OS,
or target headers. An LVGL timer chooses ANIM frames at the entry's rate;
independent-frame reconstruction permits skipped animation frames when late.
Only the image widget is invalidated by animation changes. The centered image
alpha-blends over `0x101b27`, with the first IMAGE in the top-left corner and
an ID/FPS label below. The target retains two **43,200-byte DMEM** pixel buffers
(one animated, one still), outside the LVGL heap; entries larger than that
decoded budget are refused for selection. This supports 120x120 RGB565A8 or
equivalent byte budgets, including the standard 96x96 fixtures. VIDEO has no
full-frame buffer. Decode runs in the owning LVGL task after its prior refresh
and final flush have drained. `LV BENCH` measures this scene in all three
transport modes and emits `ASSET LV src=...` with the usual render/FPS record.
`ASSET LIST` includes accumulated animation decode errors.

Simulator examples (same UI file/provider contract):

```powershell
build/host/Debug/spi_sim.exe --scene assets --pack build/assets-test.bin
build/host/Debug/spi_sim.exe --scene assets --pack build/assets-test.bin --anim a_icon --dump 1234 build/assets-scene.bmp --format rgb565s
build/host/Debug/spi_sim.exe --scene assets --pack build/assets-test.bin --bench 1000
```

The bench prints total host wall microseconds for the requested 16 ms steps,
including provider decode, LVGL rendering and synchronous panel capture. It
does not model target memory or SPI. The headless integration test checks frame
advancement, alpha/background, corner IMAGE and native/swapped equivalence.
Host tests also exercise the actual VIDEO scheduler with a mock asynchronous
DMA that detects writes into a pending source, SKIP preservation, loop rewind,
failure drain, upload bounds/CRC/sequence validation and rational deadlines.

### UART upload and detailed-content reviewer test

PSRAM storage is `[0x60001000, 0x60800000)`: a 64-byte retained-pack header
(P1) followed by **8,384,448 bytes** of pack. The first
4 KiB is kept out of use because the reference boot chain overwrites it. The
whole region is NOINIT and never a host-DMA source. A pack lives until power
loss, `ASSET FORGET` or replacement; since P1 it also survives a soft reset (see
"P1 retained pack" below).
LOAD invalidates the old PSRAM pack before receiving; an interrupted/bad upload
leaves it explicitly invalid. The immutable flash pack remains available with
`ASSET SRC flash`. COPY can also restore PSRAM. No flash writing occurs.

Generate the detailed source locally, encode at **15 FPS**, then upload:

```powershell
ffmpeg -v error -f lavfi -i "mandelbrot=s=480x480:rate=30" -t 5 -c:v ffv1 -y build/detailed.mkv
python -B tools/assetpack.py build build/detailed15.bin --exe build/host/Debug/assetpack.exe --video mandel15 build/detailed.mkv --seconds 5 --fps 15 --dither 0
python -B tools/packload.py --selftest
# Close the terminal before opening the same port in packload.
python -B tools/packload.py COM17 build/detailed15.bin
```

The commands above produced **4,385,242 B**, 75 frames, packed/raw=0.5075,
largest compressed frame 61,945 B, on this worktree's local ffmpeg build.
This fits the 8,384,512-byte limit. The reviewer's earlier conversion projected
about 5.5 MB at 15 FPS; conversion/source details change compression, so trust
`info` for the generated file. The earlier 30 FPS form was 10.96 MB and is refused.
The host tool needs an existing local pyserial installation; selftest never
imports serial or opens hardware. Default transfer is 1 Mbaud, stop-and-wait,
4096-byte chunks, 12 retries per chunk. This conservatively adapts doom_cc35's
sequence/CRC/baud-switch loader; its binary telemetry and pipelined windows
are not dependencies here. Use `--baud 4000000` to compare high-baud throughput.
At 1 Mbaud, 8N1's payload ceiling is 100 KB/s; roughly 60–95 KB/s is an estimate
before measurement, excluding potentially substantial final CRC/pack validation.
The host and board both print achieved decimal KB/s; only board numbers count
as measurements. `--corrupt-chunk 3` injects one bad payload to test retry.

After the tool closes, reopen COM17 at 115200 and run:

```text
ASSET SRC psram
ASSET LIST
ASSET PLAY mandel15
ASSET PLAY mandel15 2
ASSET SRC flash
LV SCENE assets
MEM
```

Expect `ASSET DONE 0 bytes=... crc=... elapsed_us=... KB/s=... naks=... psram_valid=1`
and a host rate, then LIST with `mandel15`, 75 frames at 15/1, and PLAY with
75/150 frames, achieved FPS no greater than 15 apart from printed rounding,
and errors=0. The detailed pack contains only VIDEO; select flash for the
ANIM/IMAGE demo. Disconnect mid-upload: allow up to 10 seconds for receiver
and replay timeouts, then reopen 115200. `ASSET SRC psram` must fail; flash
LIST/PLAY and COPY must still work. Without a panel, record console timings;
with a panel later, verify colors/alpha, stale bands, trails and loop frame zero.

### Board results to fill (no board access in A2)

| Entry | Source | Decode us avg / max | Achieved FPS | Late frames | SPI wait us/frame | Decoded/sent bytes/frame | Errors |
|---|---|---|---|---|---|---|---|
| v_motion | flash | pending | pending | pending | pending | pending | pending |
| v_motion | psram | pending | pending | pending | pending | pending | pending |
| v_sparse | flash | pending | pending | pending | pending | pending | pending |
| v_sparse | psram | pending | pending | pending | pending | pending | pending |
| mandel15 | psram | pending | pending | pending | pending | pending | pending |

`mandel15` exceeds the app slot, so flash comparison requires a shorter detailed
clip that fits the image budget, rebuilt via `ASSET_PACK`; do not try to embed
the whole 5-second detailed pack. Keep that distinction in measurement reports.

| LV assets entry/source | Mode | Render us | Render FPS | Pool high | Stack min free | Errors |
|---|---|---|---|---|---|---|
| a_icon + i_logo / flash | dtcm8s / dtcm8c / dmem16 | pending | pending | pending | pending | pending |
| a_icon + i_logo / psram | dtcm8s / dtcm8c / dmem16 | pending | pending | pending | pending | pending |

Also record COPY bytes/us/MB/s, LOAD baud/bytes/KB/s/NAKs and `MEM` after all runs.
LVGL render FPS counts redraw events; it can differ from ANIM's source rate.

### A2 offline host samples

MSVC 19.51 Win32 Debug, LV_PROF=0, 2026-11-17, one run (not target timings):

| Content | Host decode us/frame avg | Max | Frames |
|---|---:|---:|---:|
| v_motion, standard pack | 329.30 | 405.00 | 150 |
| v_sparse, standard pack | 77.60 | 357.40 | 150 |
| mandel15, commands above | 1212.57 | 1393.60 | 75 |

The shared assets scene's 1000 headless 16 ms steps took 124,781.00 host us
total (124.78 us/requested step), including decode, LVGL and capture; errors=0.
Requested steps include those with no redraw, so this is not us per actual
render event. The detailed pack was also checked against the embed tool and
rejected with `ASSET_PACK cannot fit the application slot`, as expected.
The timer test drives the owner's actual 16 ms cadence and requires 30 provider
calls (initial frame plus frames 1..29) by 992 ms. Absolute next-frame deadlines
avoid the fixed-period rounding drift that would otherwise yield only ~21 FPS.

## A2 board results (2026-11-17, board #2X, no panel attached, SPI timing real)

Full-screen VIDEO via `ASSET PLAY` (decode into DTCM bands, 8-bit DMA, SKIP bands not sent):

| Entry | Source | Target FPS | Achieved | Late | Decode µs/frame avg (max) | SPI wait µs/frame | Compressed B/frame | Sent B/frame |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| v_motion | flash | 30 | 30.000 | 0 | 10,353 (11,610) | 12,959 | 9,155 | 106,451 |
| v_motion | psram | 30 | 29.999 | 0 | 10,259 (11,483) | 13,014 | 9,155 | 106,451 |
| v_sparse | flash | 30 | 30.000 | 0 | 2,326 (8,363) | 5,299 | 188 | 32,320 |
| v_sparse | psram | 30 | 29.999 | 0 | 2,326 (8,372) | 5,298 | 188 | 32,320 |
| mandel15 (detailed, uploaded) | psram | 15 | 15.000 | 0 | 25,856 (27,054) | 3,393 | 58,372 | 115,200 |

ANIM inside LVGL (`LV SCENE assets`, `a_icon` 96x96 RGB565A8 @ 30 FPS, `LV BENCH 5`):
dtcm8s 29.9 FPS, render 3,547 µs/frame, system idle 75% (same from flash or
PSRAM; dmem16 3,846 µs, idle 70%).

Transfers: `ASSET COPY` flash → PSRAM 4.0 MB/s. `tools/packload.py` UART
upload of the 4,385,242 B detailed pack: **53 KB/s**, 82 s, 0 NAKs, CRC OK.

Findings:
- **30 FPS full-screen video works** for graphics-like content, from flash or
  PSRAM with no difference: the LZ4 decode reads little compressed data, so
  PSRAM/XIP speed doesn't matter there.
- **Detailed (camera-like) content** decodes at ~26 ms/frame: 30 FPS would
  just fit in time (~29 ms incl. SPI) but 5 s @ 30 FPS is ~11 MB, more than
  the 8 MiB PSRAM. 15 FPS (4.4 MB) plays perfectly. Options: ≤3.5 s at 30 FPS,
  15–20 FPS, or a denser codec.
- The UART path (53 KB/s) is fine for tests; A3's Wi-Fi upload should be faster.

## A3 OTA packs (offline implemented; board measurements pending)

See [wifi.md](wifi.md) for build/join/endpoints, complete memory placement,
HTTP ownership/failure handling and exact board commands. This task uses PSRAM
only, with no flash writes or persistent A/B slots. Wi-Fi defaults on; its
327,680-byte shared RTOS heap reserves the top of PSRAM, reducing pack capacity
to **8,056,768 B** (8,056,832 B before the P1 header) at the `0x60001040` pack
base. Both the 1,464,598-byte
standard pack and the documented 4,385,242-byte `mandel15` fit. WIFI=0 has
8,384,448 B (A2: 8,384,512 B). UART LOAD/COPY observes the selected build's cap.

```powershell
python tools/wifi.py --port COM17 --credentials secrets/wifi.json join
python -B tools/packpush.py <IP> build/assets-test.bin --play v_motion
python -B tools/packpush.py <IP> build/detailed15.bin --play mandel15
```

Success validates the whole pack and entry CRCs before selecting PSRAM. An
interrupted/corrupt upload invalidates PSRAM and returns playback to flash.
Existing VIDEO is stopped at a complete frame boundary before overwrite;
LVGL is paused/drained until upload validation completes. With connected idle
Wi-Fi or a status loop, playback continues normally and must be measured for
radio/CPU contention. The reference CPU HIF bounce avoids the secure-uDMA
PSRAM bounce's interrupt blackout; other SDK critical sections remain possible.

| Upload content | Bytes | Board KB/s (includes validation) | Host KB/s | CRC / entries | Result |
|---|---:|---|---|---|---|
| Standard test pack | 1,464,598 | pending board | pending | pending / 4 | pending |
| Detailed mandel15 | 4,385,242 (verify local file) | pending board | pending | pending / 1 | pending |

| Wi-Fi load | Entry/source | Frames | FPS | Late | Decode us avg/max | SPI wait us/frame | Errors |
|---|---|---:|---|---|---|---|---|
| Joined idle | v_motion/psram, 3 loops | 450 | pending | pending | pending | pending | pending |
| GET /status at 10 Hz | v_motion/psram, 3 loops | 450 | pending | pending | pending | pending | pending |
| Joined idle | mandel15/psram | 75 | pending | pending | pending | pending | pending |

| Fan scene with Wi-Fi | Mode/demo | idle_pct | task_busy_pct | render_us | Pool high / stack min | RTOS/lwIP min |
|---|---|---|---|---|---|---|
| Joined idle, LV BENCH 10 | all 3 modes, sweep + realistic | pending | pending | pending | pending | pending |

Record upload-during-VIDEO preemption, interrupted upload recovery, HTTP 411/
413/422 behavior and repeated join/leave/status heap stability as well. No
radio-time FPS, upload throughput or panel validation is claimed offline.

## P1 retained pack (offline implemented; board confirmation pending)

A pack uploaded into PSRAM (`POST /pack`, `ASSET LOAD`, `ASSET COPY`) is selected
again after a soft reset. Power loss still discards it; P2 adds flash.

**Layout.** `0x60001000` holds a 64-byte header (`assets/asset_retain.h`, section
`.asset_psram_hdr`); the pack starts at `0x60001040` (`.asset_psram`), both
32-byte aligned and both NOINIT. Capacity is 64 bytes smaller (Wi-Fi 8,056,768 B,
`CC35_WIFI=0` 8,384,448 B). Little-endian words:

| Offset | Field |
|---:|---|
| 0 | magic `SPRT` (0x54525053) |
| 4 | format version = 1 |
| 8 | state: 1 = UPLOADING, 2 = COMMITTED |
| 12 | pack bytes |
| 16 | pack CRC32 (the pack header's own whole-pack CRC, offset 28 of the pack) |
| 20 | upload sequence, previous valid sequence + 1, never 0 |
| 24..55 | reserved, zero |
| 56 | CRC32 of bytes 0..55 |
| 60 | inverted magic |

**Lifecycle.** Every PSRAM writer calls `asset_player_retain_begin()` before the
first pack byte is written: it drops the PSRAM source, writes an UPLOADING header
and flushes the D-cache (PSRAM is write-back cached; the chip only has a
whole-cache flush). Only after `asset_pack_open` passed (whole-pack CRC, every
entry CRC, canonical bounds) is the pack flushed, then the COMMITTED header is
written and flushed again. A reset at any moment therefore finds UPLOADING or
the older header, never a COMMITTED header over half-written bytes. A failed
upload leaves UPLOADING in place.

**Boot (`asset_player_restore`, before `LCD INIT`, LVGL and the asset service).**

1. Header check: magic, inverted magic, header CRC, version, state, size in
   `[32, capacity]`. No header at all (power-cycled or forgotten PSRAM) costs
   nothing and prints `ASSET RESTORE none reason=no_header`.
2. Committed header: the pack's own CRC field must equal the header CRC, then
   `asset_pack_open` re-validates every byte (PSRAM can decay; a header alone
   proves nothing). The time is measured and printed.
3. Success selects PSRAM: `ASSET RESTORED bytes=<n> crc=<hex> seq=<n> ms=<t>`.
   Anything else prints `ASSET RESTORE invalid reason=<magic|version|header_crc|
   interrupted_upload|state|size|pack_crc|pack_invalid> [detail=<pack error>]
   ms=<t>` and the flash pack stays selected. A header whose pack no longer
   validates is cleared so the next boot does not repeat the long check.

`ASSET LIST` shows `restored=0|1 seq=<n>`; `GET /status` has
`"restored":true,"seq":<n>` in `pack`. Starting a new upload (or `ASSET FORGET`)
clears `restored`.

| Event | Pack in PSRAM afterwards |
|---|---|
| `RESET` console command (`Power_reset`, RSTCTL.SOCAON) | Kept; boot prints `ASSET RESTORED` |
| Watchdog / fault reset | Expected kept, **not verified**: no watchdog is used here and the boot chain's PSRAM behaviour on those resets is undocumented |
| Reset during an upload (HTTP or UART) | Invalid: `ASSET RESTORE invalid reason=interrupted_upload` |
| `ASSET FORGET` then reset | `ASSET RESTORE none` |
| Power cycle / re-programming that removes power | Gone: `ASSET RESTORE none` (garbage never matches magic, header CRC and pack CRCs) |
| Different firmware layout (smaller capacity) | Rejected by the size check, or by the pack CRC, never trusted |

**Reset method.** `Power_reset()`, which writes `PRCM_AON.RSTCTL.SOCAON`. It is
what doom_cc35 used and measured (chip-limits #13: only PSRAM page 0 differed
after it). CMSIS `NVIC_SystemReset` only requests a core reset; its effect on the
PSRAM controller is unverified, so it was not used. Before resetting, the console
prints `RESET soft reset via Power_reset`, waits 20 ms for the UART FIFO (the
SDK has no TX flush) and flushes the D-cache.

**Validation time.** `asset_pack_open` reads the pack twice (whole-pack CRC and
each entry's CRC) plus the block tables. The CRC loop was changed from bit-serial
to a 16-entry nibble table (same values, checked against the old loop in
`tests/test_asset_retain.c`), cutting 8 inner steps per byte to 2. Expected on the
board (estimate, not measured): about 0.4 to 0.8 s for the 1,464,598-byte test
pack and 1.2 to 2.4 s for the 4,385,242-byte `mandel15` pack, i.e. a fraction of
the 4 MB/s upload rate. The real figure is the `ms=` field of the boot line. The
check is never skipped.

## P1 board results (2026-11-18, board #2X, Wi-Fi image)

| Test | Result |
|---|---|
| Upload test pack, `RESET` | `ASSET RESTORED bytes=1464598 crc=ca770ab0 seq=2 ms=600`; `ASSET LIST src=psram restored=1`; `ASSET PLAY v_motion` 30 FPS, late 0 |
| Upload 4.4 MB `mandel15`, `RESET` | `ASSET RESTORED bytes=4385242 seq=3 ms=1786`; repeated resets restore again |
| Upload aborted at 327 KB (client killed, 5 s stall timeout), `RESET` | `last_upload ok=false`, `psram_valid=false`, src=flash; boot: `ASSET RESTORE invalid reason=interrupted_upload ms=0` |
| `ASSET FORGET`, `RESET` | `ASSET RESTORE none reason=no_header ms=0` |
| Upload speed with the table CRC | 730–740 KB/s (was 484) |

Known limits: `RESET` typed during an upload is only processed after the upload
ends; Wi-Fi isn't rejoined after a reset (W1); `/status` reported
`pbuf_used`/`pbuf_max` as wrapped negative numbers once (stats bug, harmless).
A power cycle loses PSRAM; P2 adds the flash fallback below.

## P2 flash persistence

Packs remain opaque to the store: `asset_pack_open` validates them without
depending on VIDEO/ANIM/IMAGE types. The pack format is unchanged. Both firmware
variants now embed the **62,358-byte short test pack** as the immutable fallback.
The regular 1,464,598-byte test pack and 4.4 MB detailed pack still fit PSRAM,
but exceed the persistent capacity and are refused by SAVE.

### Layout and capacity

Toolbox 4.3.23, IS25WJ032F, 4 MiB, PSRAM enabled, OTA off; all physical ranges
are half-open. Generated SysConfig values are checked at build and at runtime.

| Region | Physical start | Exclusive end | Bytes |
|---|---:|---:|---:|
| Boot / TI BL2 / WSOC | `0x000000` | `0x0da000` | 892,928 |
| Protected-storage manifest | `0x0da000` | `0x0db000` | 4,096 |
| Pack store (single slot) | `0x0db000` | `0x21b000` | 1,310,720 |
| SDK NVS | `0x21b000` | `0x23b000` | 131,072 |
| SDK keys | `0x23b000` | `0x245000` | 40,960 |
| Signed app slot incl. reserved prefix | `0x245000` | `0x400000` | 1,814,528 |

The store uses logical `0xa00db000`, a **64-byte envelope**, and payload at
physical `0x0db040`: **1,310,656 B usable (1,280 KiB minus 64 B)**. The signed
app payload budget is **1,806,336 B** (slot minus 8 KiB). The audit enforces at
least **65,536 B of headroom**, limiting the signed image to 1,740,800 B.
The previous Wi-Fi image was 1.68 MB; a 1,464,598-byte store would leave too
little growth margin. A/B halves would reduce usable capacity to 655,296 B each.
One slot is recommended for this POC: it doubles pack capacity, with the
built-in pack available if a replacement is interrupted. It does **not** preserve
the previous stored pack during a failed replacement.

The store envelope is little-endian: magic `SPSF` at 0, version=1 at 4, pack
size at 8, pack CRC at 12, nonzero upload sequence at 16, zero reserved words
20..55, CRC32 of bytes 0..55 at 56, inverted magic at 60. Save revalidates the
pack before erasing, erases the header sector first and enough 4 KiB sectors
for the new payload, programs the payload in 256-byte chunks, compares every
read-back byte against the validated PSRAM source, writes header bytes 4..63,
then commits the magic at 0..3 and verifies the complete header. No valid header
can advertise a half-programmed payload. ERASE invalidates/verifies the first
sector only; it is not a secure wipe of old payload bytes.

### Handoff and boot ownership

`ASSET SAVE` and bodyless `POST /save` require a fully validated retained PSRAM
pack no larger than the store. Selecting `ASSET SRC psram` is not required:
the saved object is the retained pack, even if the built-in pack is selected.
`ASSET ERASE` needs no pack. Both stage a 32-byte NOINIT record at high DRAM
`0x2807ffe0` (outside the ordinary DRAM region and ROM/BL2 low scratch): magic
`SPSQ`, version=1, operation (SAVE=1/ERASE=2), size, CRC, sequence, record CRC
over bytes 0..23, inverted magic. ERASE has zero size/CRC/sequence.
`cc35_cache_flush()` masks interrupts and flushes the record. Uploads and new
commands are blocked until `cc35_system_reset()` runs after two seconds,
allowing HTTP to return `202 {"ok":true,"reset":true}`. Invalid requests return
409 with a clear reason (including `capacity=1310656` for oversized packs).
CRC detects corruption, not authenticity; the existing trusted-LAN model remains.

Early boot, after console/timebase but **before LCD, LVGL, the service or Wi-Fi**:

1. Revalidate P1's retained PSRAM pack.
2. Validate and clear/flush the handoff **before any erase**, including invalid
   records. A SAVE must match retained size, CRC and sequence; otherwise report
   `ASSET SAVE failed reason=retained_mismatch`. No failure can cause a retry loop.
3. Open the bounded SDK `XMEMWFF3` vendor region. Only this boot function opens
   the write guard; every erase/write checks it. Close the guard and SDK handle
   before returning, so no flash IO remains available after radio startup,
   including after `WIFI LEAVE`. SDK internal page staging and CRAM-resident
   FlashWFF3/OSPI routines are the same path doom's `standalone.c` used.
4. Prefer validated retained PSRAM (`src=psram`). Otherwise load the stored pack
   through XMEM's internal CPU/DMA bounce into the existing PSRAM buffer and
   run `asset_pack_open` (`src=store`). Invalid/absent store falls back to the
   embedded pack (`src=builtin`). The source table is tested for every combination.

The store-loaded copy deliberately has **no committed P1 header**, so successive
resets still report `store`; no extra pack-sized RAM buffer is reserved. Upload
or COPY replaces that working copy and drops its view. A failed upload uses
`builtin`; RESET reloads the persistent store. `ASSET FORGET` drops the PSRAM
header/view and selects builtin immediately; RESET can still load the store.
`ASSET SRC flash` remains an alias selecting builtin. ERASE removes only the
store; a separately retained uploaded pack still wins until FORGET.

Boot prints `ASSET BOOT src=psram|store|builtin bytes=...`. LIST uses the same
source names; `/status` uses `pack.source` and adds `pack.store_capacity`.
Success prints:

```text
ASSET SAVED bytes=<size> crc=<hex> seq=<upload sequence> erase_ms=<n> write_ms=<n> verify_ms=<n>
```

Failure prints `ASSET SAVE failed reason=<reason>` and boot continues.
ERASE prints `ASSET ERASED` or `ASSET ERASE failed reason=...`. Timings use
the LFCLK RTC `TIME1U` counter, independent of masked RTOS ticks; unsigned deltas
are accumulated per IO. `write_ms` covers payload programming; `verify_ms`
includes readback and the header commit. Validation before erase is additional.

No erase/program duration has been measured on this board. Planning example
only: assuming 50 ms per 4 KiB sector and 1 ms per 256-byte page, the short pack
needs 16 sectors / 244 payload page writes (~0.8 s erase / ~0.25 s program); a full
store needs 320 sectors / 5,120 payload writes (~16 s / ~5.1 s). Driver overhead,
flash variation and readback/validation add time. Record the actual printed
fields; do not use these assumptions as a timeout or performance guarantee.

### Reviewer procedure (board #2X only; implementation used no hardware)

Build/flash this P2 layout using the usual reviewed signing/programming procedure.
The layout changes NVS/key/app offsets: old-layout firmware must not later be
flashed expecting to preserve this store. Same-layout normal programming omits
protected storage/factory reset and is audited to preserve it; board confirmation
of reflash preservation remains pending.

Generate a fitting test pack (contains `v_motion`, six frames at 30 FPS):

```powershell
python -B tools/assetpack.py testpack build/p2-test.bin --exe build/host/Debug/assetpack.exe --short
```

Open COM17, 115200 8N1. Substitute your SSID/password in the console:

```text
WIFI JOIN <ssid> <password>
WIFI STATUS
```

Use the address printed by WIFI UP as `<IP>`:

```powershell
python -B tools/packpush.py <IP> build/p2-test.bin
```

Then in the console:

```text
ASSET LIST
ASSET SAVE
```

Expect `src=psram`, then `ASSET SAVE staged; reset in 2 s`, RESET,
`ASSET SAVED bytes=62358 crc=... seq=... erase_ms=... write_ms=... verify_ms=...`,
and `ASSET BOOT src=psram`. Record times and MEM stack/heap minima. Require
console minimum free >=1024 B after early save. Wi-Fi does not auto-rejoin.

```text
ASSET FORGET
RESET
ASSET LIST
ASSET PLAY v_motion
```

Expect `ASSET STORE loaded`, `ASSET BOOT src=store`, LIST `src=store`, PLAY
`frames=6 errors=0`. Unplug **all USB/external power**, then restore power:
expect `src=store` again; PLAY must still work with correct panel colors.

```text
ASSET ERASE
```

Wait for automatic reset and `ASSET ERASED`, then:

```text
RESET
ASSET LIST
```

Expect `src=builtin`; this sequence previously forgot the retained upload.
If testing ERASE immediately after SAVE, run FORGET before the final RESET.

For HTTP SAVE, rejoin Wi-Fi, push `build/p2-test.bin`, then:

```powershell
curl.exe --request POST --header "Content-Length: 0" http://<IP>/save
```

Expect 202/reset JSON and the same saved/boot lines. With no retained pack,
expect 409 `no valid retained PSRAM pack`, no reset. To test oversize, generate
the ordinary pack without `--short`, rejoin after reset and upload it:

```powershell
python -B tools/assetpack.py testpack build/p2-oversize.bin --exe build/host/Debug/assetpack.exe
python -B tools/packpush.py <IP> build/p2-oversize.bin
```

`ASSET SAVE` and `/save` must refuse with `pack exceeds store capacity=1310656`,
without reset or store mutation. The uploaded pack remains playable in PSRAM.
An optional power-cut-during-save test must either retain an untouched old slot
(before its first erase), load a complete newly committed pack, or boot builtin;
never advertise a corrupt store. P1 can still win if PSRAM stayed powered.

Host tests cover envelope corruption/torn headers/size bounds, handoff validation
and matching, all source priorities, interrupted IO and readback corruption.
The production boot adapter is tested with fake XMEM for consume-once, SAVE,
load, ERASE, mismatch/layout/IO errors and closed write guards. HTTP parser and
production socket adapter tests include `/save` success/refusal and body/query
rejection. Offline checks do not establish power-cut behavior or runtime stacks.

P2 final offline results: `scripts/check.ps1 -Clean` passed **22/22 main CTests
and 4/4 firmware helper CTests**, with a subsequent check after the final page-write
adjustment also passing. `scripts/build-fw.ps1 -Clean` and the clean
`-MakeVariables CC35_WIFI=0` build both passed with **0 project / 0 generated/SDK
warnings** and passing audits. Signed sizes are **1,689,736 B** (Wi-Fi) and
**542,260 B** (offline), leaving **116,600 B** and **1,264,076 B** in the
1,806,336-byte payload budget. The [memory report](memory-map.md) contains both
regenerated maps and the P1/P2 comparison. No board measurements were made.

## P2 board results (2026-11-18, board #2X, Wi-Fi image)

| Test | Result |
|---|---|
| Push `p2-test.bin` (62 KB) over Wi-Fi, `ASSET SAVE` | Reset handoff, then `ASSET SAVED bytes=62358 crc=df3ea75f seq=1 erase_ms=404 write_ms=68 verify_ms=15` |
| `ASSET FORGET`, `RESET` | `ASSET STORE loaded bytes=62358 seq=1 capacity=1310656`, `src=store`; `ASSET PLAY v_motion` 30.0 FPS, late 0 |
| USB unplugged and replugged (power cycle) | `ASSET LIST src=store valid=0` (PSRAM lost, flash pack used) |
| `ASSET ERASE` | `staged; reset in 2 s`, then on boot `ASSET ERASED`, `ASSET STORE unavailable reason=header`, `ASSET BOOT src=builtin` |
| `ASSET SAVE` of the 1.46 MB test pack | Refused: `pack exceeds store capacity=1310656` |

Not tested: a power cut in the middle of a save (by design it leaves no stored
pack, so the boot falls back to the built-in pack). The boot banner still says
`A3`; it should show the real build tag.

## X2: external-flash packs, UART upload and streaming playback

(Implemented and host-tested; board results pending, see the plan in
[firmware.md](firmware.md#x2-video-packs-on-the-external-flash-uart-upload-and-streaming-playback).)

The external 16 MiB NOR flash from X1 now holds one persistent asset pack of up to
16,773,120 B, uploaded over the UART loader and played by **streaming**: the pack is never
copied into PSRAM as a whole. This is what makes long, detailed videos possible: a pack
must otherwise fit PSRAM (7.0 MB with the ring below) or the internal store (1.31 MB).
No Wi-Fi is involved (X2w adds the HTTP path later).

### Format change: long VIDEO entries

The 150-frame / 5 s VIDEO cap is gone. A VIDEO is limited like every other entry:
<=18,000 frames and <=30 FPS (10 min at 30 FPS), 240x240, wire RGB565. Nothing else about
the pack changed: the same pack rebuilt with the new converter is byte-identical (checked
with SHA-256 for the short test pack, the 1,464,598 B test pack and the 4,385,242 B
`mandel15` pack). `assetpack.py` accepts any `--seconds` whose frame count stays within
18,000; the default stays 5 s. AUDIO keeps its 150 frames / 5 s limit, which an AUDIO entry
must match against its video, so a long clip carries no audio; a pack with audio can be
listed on the xflash but its video does not play from there (`unsupported`).

Each source keeps its own byte budget; the format does not know about them:

| Source | Bytes available | Where it is checked |
|---|---:|---|
| Built-in (app slot, `ASSET_PACK`) | what fits the signed image (headroom audit >= 64 KiB) | `embed_assets.py`, link, `fw_audit.py` |
| Internal store (P2) | 1,310,656 | `ASSET SAVE` |
| PSRAM, Wi-Fi + X2 (default) | **7,007,104** | `ASSET LOAD`, `POST /pack` |
| PSRAM, `CC35_WIFI=0` with X2 | 7,334,784 | `ASSET LOAD` |
| PSRAM, `CC35_XFLASH=0` | 8,055,680 with Wi-Fi, 8,383,360 without it | `ASSET LOAD`, `POST /pack` with Wi-Fi |
| External flash (X2) | 16,773,120 (device 16 MiB - 4 KiB) | `ASSET LOAD ... xflash`, `tools/packload.py --dest xflash` |

X2 reserves 1,048,576 B for its streaming ring. The capacities above include
1,088 B for the per-play histogram. `CC35_BENCH_TRACE=1` reduces each PSRAM
capacity by 524,288 B for the timeline. `ASSET LIST` prints the running build's
`capacity=` and `ring_bytes=`. A part larger than 16 MiB
(`XF INFO limited=1`) is capped at its first 16 MiB.

### Store layout

| Device address | Content |
|---:|---|
| `0x000000` | 64-byte **envelope**, little-endian words: magic `SPXF` (0x46585053), version 1, pack size, pack CRC (the pack's own CRC field), upload sequence (never 0), reserved zeros (20..55), CRC32 of bytes 0..55, inverted magic. Same shape as the internal store's `SPSF` envelope, with its own magic so one cannot be mistaken for the other |
| `0x000040` | 16-byte **interrupted-upload marker**: magic `SPXU`, sequence, size, inverted magic. Written right after the envelope sector is erased, so a failed upload is reported as `interrupted_upload` instead of looking like a blank flash |
| `0x001000` | pack bytes 0 .. size-1 |

Capacity = device bytes - 4096. Sector 0 holds only the envelope and the marker.

**Erase and program.** The upload erases the envelope sector first (the old pack is gone from
that moment), then erases ahead of the write pointer only: 4 KiB sectors up to the first 64 KiB
boundary (device `0x10000`), 64 KiB blocks after that, 4 KiB sectors again for the last
partial block, and never past the pack's last 4 KiB sector. A part without a 64 KiB erase
opcode uses sixteen 4 KiB erases (the driver refuses a missing opcode before any bus
traffic). Payload is programmed in the 4096-byte chunks the loader delivers; the driver
splits them into 256-byte pages. Erasing lazily keeps `ASSET READY` fast (the host waits for
it) and leaves the unused rest of the chip untouched.

**Commit order** (`asset_xstore_*`, tested against a fake NOR that fails at every operation):

1. read the old envelope for its sequence, erase sector 0, read it back blank;
2. program the interrupted-upload marker;
3. erase ahead and program the payload chunk by chunk;
4. one sequential pass over the flash through a 16,320-byte window computes the ordinary
   CRC32 of every byte (compared with the CRC announced by `ASSET LOAD`), the pack CRC (its
   own field read as zero), every entry's CRC, and then validates every block table
   (and audio descriptors) with the same rules as `asset_pack_open`;
5. program envelope bytes 4..63, then the magic word at 0..3, and read all 64 bytes back.

Every prefix of that sequence leaves sector 0 without a valid envelope (the magic is the last
thing programmed), so the store is valid only after step 5. A failed erase of the very first
sector changes nothing and the old pack stays valid; every later failure leaves the store
invalid. The host test cuts a 1.38 MB upload at each of its 376 erase/program operations and
checks exactly that, then recovers with a normal upload.

**Opening.** `ASSET SRC xflash`, `ASSET LIST` and `ASSET PLAY` trust a valid envelope plus the
pack header and manifest checks (magic, version, record sizes, count, size equal to the
envelope's, the header's CRC field equal to the envelope's, every manifest record's name,
limits, canonical offsets, duplicate names and audio/video linkage). That reads 64 + 32 +
80 x entries bytes and **no payload**, so nothing is slow at boot or when selecting the
source (the boot path does not touch the store at all). The whole-pack CRC runs once at
upload end and again on demand with `ASSET VERIFY` (about 5 s for 16 MB at 40 MHz,
estimated from X1's 3.4 MB/s into DMEM plus CRC time; the board prints the real number).
Per-frame sanity checks (codecs, sizes, contiguity, no SKIP in frame 0) run while streaming,
because the open-time checks do not cover descriptor tables.

### Upload

`ASSET LOAD <bytes> <crc32hex> [baud] xflash` uses the A2 wire protocol unchanged (4096-byte
chunks, sequence numbers, CRC32, ACK statuses, 12 retries, baud switch, `X` confirmation);
only the destination differs. `tools/packload.py <port> <pack> --dest xflash` first asks the
board `ASSET XINFO`, checks the size against **the capacity the board reports** and sends
the command with the `xflash` word. Every accepted chunk is programmed before it is
acknowledged. A flash error ends the transfer at once (sticky failure: a chunk that may be
partly programmed is never retried into the same range). The PSRAM pack, its retained header and the
internal store are untouched by an xflash upload.

```text
ASSET DONE 0 bytes=<n> crc=<hex> elapsed_us=<n> KB/s=<n> naks=<n> dest=xflash xflash_valid=1 program_ms=<n> erase_ms=<n> verify_ms=<n> entries=<n> seq=<n> xf_hz=40000000
```

`elapsed_us` and `KB/s` include the read-back and validation; `program_ms`, `erase_ms` and
`verify_ms` are the flash driver's own time (`verify_ms` = read-back pass + envelope commit).
On failure the first field is the `asset_error_t` (8 = flash I/O) and `reason=` names the step
(`erase`, `program`, `pack_invalid`, `readback_crc`, `incomplete`, `commit`). The loader, the
upload command and the playback raise SPI0 to 40 MHz for their duration (X1 measured it clean)
and put `XF CLK` back afterwards; the DONE line prints the clock used.

Rate estimate (not a measurement): the board programs a 4 KiB chunk in about 11 ms (X1: 383
kB/s at 40 MHz) plus 5 ms of erase share, then ACKs, so the stop-and-wait loop adds about
16 ms to each chunk's wire time: 1 Mbaud is wire-bound at roughly 70 KB/s (a 11.7 MB pack in
about 170 s), 4 Mbaud at roughly 150 KB/s. The board result decides the default baud.

### Streaming playback

`ASSET PLAY <id> [loops]` on a VIDEO of the selected xflash store:

- **Ring.** Eight 128 KiB slots (1 MiB, `.asset_ring`, NOINIT, the top of the PSRAM pack region
  below the RTOS heap). A frame is at most 8 descriptors (96 B) plus 115,200 payload bytes, so
  one slot always holds one whole frame and the decoder never handles a wrap.
- **Producer.** A task at the X1 bench task's priority, with a 3 KiB DMEM stack, reads frame
  N+k with two reads: the 96-byte descriptor table slice (plus the next frame's first
  descriptor, which marks where this payload ends) and then the frame's whole contiguous
  payload (up to 115,200 B in one call; the driver moves it as 4 KiB DMA jobs into DMEM and
  copies to PSRAM, the 2.3 MB/s path X1 measured while a video played). It rewrites the
  descriptor offsets relative to the slot, so the slot is a one-frame VIDEO entry.
- **Consumer.** The ordinary PSRAM decode path: `asset_video_begin()` on the slot's view and
  `asset_playback_frame()`, the same code that plays a mapped pack, then the slot is freed.
  A host test decodes a 90-frame pack through the ring and through the mapped decoder and
  compares the panel after every frame.
- **Prefill** of the whole ring before the first frame (`prefill_ms`), excluded from the
  playback clock. If the next slot is not ready the consumer **waits** (never skips: SKIP
  bands depend on the previous frame) and counts `underruns` and `stall_us_max`; the stall
  counts toward lateness.
- **Loops.** The producer continues with frame 0 right behind the last frame, so a loop
  boundary needs no second prefill and no gap (the spec text said "restart and re-prefill";
  this is the same restart, kept ahead of the consumer). Frame 0 never contains SKIP bands, so
  the panel is rebuilt completely at each loop.
- **Errors and aborts** (flash error, bad frame, decode or DMA error, Wi-Fi upload request):
  the producer is stopped and waited out (at most one frame read, ~50 ms), the last LCD DMA
  drains, the ring is freed and the flash clock restored.
- **Busy.** While a stream or an xflash upload runs, `XF` commands except `XF STATUS` answer
  `XF error=busy`; a stream or upload cannot start while `XF BENCH` runs.

PLAY report: the usual line with `src=xflash`, plus
`underruns=<n> stall_us_max=<n> prefill_ms=<n> flash_kbs=<n> flash_need_kbs=<n> ring_slots=8 xf_hz=<n>`.
`flash_kbs` is the rate while the producer was inside a read (the capacity of the path);
`flash_need_kbs` is the average rate the clip asked for during playback.

### Capacity of 16,773,120 B for the detailed clip

The test clip is a Mandelbrot zoom at 240x240 (compresses like natural video: 45-51% of raw
with LZ4), scaled by the converter from `mandelbrot=s=480x480:rate=30`. Sizes are measured
with the host `assetpack.exe` (Debug), dithering off:

| Pack | Frames | FPS | Pack bytes | Bytes/frame (avg, max) | Needs | Duration that fits 16,773,120 B |
|---|---:|---:|---:|---:|---:|---:|
| `x2_m15` | 225 | 15 | 11,716,034 | 52,071 / 62,170 | 0.78 MB/s | 21.5 s (322 frames) |
| `x2_m20` | 200 | 20 | 11,260,004 | 56,299 / 62,369 | 1.13 MB/s | 14.9 s (297 frames) |
| `x2_m30` | 180 | 30 | 10,625,664 | 59,031 / 62,369 | 1.77 MB/s | 9.5 s (284 frames) |

X1 measured 2.33 MB/s from flash into PSRAM during a 30 FPS video, so 15 and 20 FPS have
headroom and 30 FPS is the limit case (76% of the measured rate, before the CPU contention
of a 26 ms decode). Content that compresses like UI graphics (`v_motion`: 9 KB/frame) holds
well over 30 minutes' worth of frames, bounded by the 18,000-frame limit.

Rebuild:

```powershell
ffmpeg -v error -f lavfi -i "mandelbrot=s=480x480:rate=30" -t 15 -c:v ffv1 -y build/detailed15s.mkv
python -B tools/assetpack.py build build/x2_m15.bin --exe build/host/Debug/assetpack.exe --video m15 build/detailed15s.mkv --seconds 15 --fps 15 --dither 0
python -B tools/assetpack.py build build/x2_m20.bin --exe build/host/Debug/assetpack.exe --video m20 build/detailed15s.mkv --seconds 10 --fps 20 --dither 0
python -B tools/assetpack.py build build/x2_m30.bin --exe build/host/Debug/assetpack.exe --video m30 build/detailed15s.mkv --seconds 6 --fps 30 --dither 0
```

(`build/` is ignored; a pack is an ordinary file and can be copied to another PC.)

### Host tests (run by `check.ps1`)

| Test | Covers |
|---|---|
| `asset_xstore_upload_commit` | envelope words, torn/short/corrupt headers, the commit order, the interrupt sweep (fail at every erase/program operation), erase-ahead bounds (aligned, in order, never past the pack end, 64 KiB blocks only when aligned), windowed validation giving the same verdict as `asset_pack_open` for 25 re-signed edits of a video pack and an A/V pack, bit flips found by the read-back CRC, read failures, the UART chunk path with corrupt/duplicate/failing chunks |
| `asset_stream_ring_long_video` | frame assembly vs the mapped decoder (90 frames, all codecs, panel compared after every frame), ring order under six producer/consumer schedules over three loops including underruns, a held slot never overwritten, error stickiness, damaged descriptors, the long-VIDEO limits (151, 160, 400, 18,000 and 18,001 frames, 31 FPS) and window-size independence of the scan |
| `packload_protocol` | `--dest xflash`: capacity query, size check against the board's capacity, command text, DONE validation, refusals |
| `asset_runtime` | PSRAM capacity unchanged without the ring |

## VP1 video encoding and playback

`tools/assetpack.py build` accepts per-entry `--denoise` (one to four
colon-separated `hqdn3d` strengths), `--bits 4|5|6`, and `--crop-x 0..1`.
For a wide source, 0 crops at the left edge, 0.5 centers the crop, and 1
crops at the right edge. The RGB channels round to the nearest quantization
step and clamp at 255 before the existing RGB565 conversion. Alpha, when
present, is preserved. Omit the options to use the existing conversion.

Use this command to build the first five seconds of the local reference clip.

```powershell
python -B tools/assetpack.py build build/vp1-real.bin --video v_real video_From31s_to.mp4 --seconds 5 --fps 30 --bits 4 --denoise 6:4:9:7 --no-audio
```

The owner's reference run produced about 0.84 MB/s at these settings.
Keep the local video and generated pack out of version control. Use
`--crop-x` if the subject is off-center.

VP1 uses the existing SKIP/LZ4/RAW band layout and high-byte-first RGB565.
`host16dmem` swaps each decoded band in RAM so 16-bit SPI emits the same
wire bytes. CPU and uDMA prefetch use only committed mapped PSRAM packs.
Built-in flash and X2 streaming continue to decode directly. The
[VP1 board handoff](tasks/VP1-board-handoff.md) lists the firmware flags
and playback checks.

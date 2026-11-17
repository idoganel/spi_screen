# Asset packs (A1)

An offline, allocation-free decoder and a PC encoder for panel video and LVGL
images. No filesystem, OS, LVGL types, or memory allocation is used in `assets/`.
The one external decode symbol is `LZ4_decompress_safe`. The immutable pack stays
owned by its caller. Only use entry/block views returned from a successfully
opened pack; do not construct unvalidated views or modify the backing bytes.

## Binary format, version 1

All integers are unsigned little-endian; offsets count bytes, not C structs.
There is no alignment padding. Header, manifest, entry regions and each entry's
payload blocks are contiguous in manifest/frame/band order. Canonical offsets
prevent aliasing, overlaps, holes and trailing data. No native pointers or LVGL
image headers are serialized. Entry names are the string IDs used by the CLI.

Header (32 bytes):

| Offset | Bytes | Field |
|---:|---:|---|
| 0 | 8 | ASCII `SPASSET1` |
| 8 | 4 | Format version = 1 |
| 12 | 4 | Exact total pack bytes |
| 16 | 4 | Entry count, 1..256 |
| 20 | 4 | Manifest record size = 80 |
| 24 | 4 | Manifest offset = 32 |
| 28 | 4 | Whole-pack CRC32, treating these four bytes as zero |

Manifest record (80 bytes per entry):

| Offset | Bytes | Field |
|---:|---:|---|
| 0 | 32 | ID/name: 1..31 ASCII letters, digits, `_`, `-`, NUL then zero padding; unique |
| 32 | 4 | Type: VIDEO=1, ANIM=2, IMAGE=3 |
| 36 | 4 | Width in pixels |
| 40 | 4 | Height in pixels |
| 44 | 4 | Frame count |
| 48 | 4 | FPS numerator |
| 52 | 4 | FPS denominator |
| 56 | 4 | Pixel format: wire RGB565=1, native RGB565=2, RGB565A8=3 |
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
| 0 | 4 | Codec: SKIP=0, LZ4=1, RAW=2 |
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
1..10000, ratio <=120 FPS. VIDEO additionally requires 240x240, <=150 frames,
<=30 FPS and <=5 seconds. IMAGE has exactly one frame. The converter accepts
integer FPS; rational rates are representable in the format. These are format
limits; the device must impose its own storage budget before receiving a pack.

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

For A3 persistent storage, use **two whole-pack slots** with a separate commit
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

# VP1 board handoff

Use board #2X with the product layout, SPI1 at 40 MHz, and the same
Wi-Fi setup and fan speed throughout. These steps are for the board
owner. Use the [D9b build, flash and join procedure](D9b-board-handoff.md)
with `CC35_SIV_OTA=1 CC35_MEDIA_PRIO=2 CC35_VIDEO_PROFILE=1` on every
build below. V5 keeps the player at priority 8 and audio at 9. The SIV
test image has the known signed 64 KiB audit exception. Require zero
project warnings, successful bundle creation, and passing placement
checks before using a variant.

Generate both packs and prepare one OTA verify payload to reuse.

```powershell
python -B tools/assetpack.py testpack build/vp1-synthetic.bin
python -B tools/assetpack.py build build/vp1-real.bin --video v_real video_From31s_to.mp4 --seconds 5 --fps 30 --bits 4 --denoise 6:4:9:7 --no-audio
python -B tools/bench_containers.py build/fw/toolbox/primary_vendor_image.sign.bin --out build/bench/vp1-payload
```

## 1. Measure memory and decode

Upload `build/vp1-synthetic.bin` with `tools/packpush.py <IP> <pack>`
and select it with `ASSET SRC psram`. Save the boot `TIMEBASE` line,
`BENCH INFO` and the complete output from `MEM BENCH`.

Expect one sample ID, six bandwidth rows (three regions, two cache
states) and 24 LZ4 rows (three sources, two destinations, two cache
states, SPI idle and active). The LZ4 output size should be 16,320 bytes,
the CRC should match across all 24 rows, and every row should have
`error=0`. `spi_busy=1/1` means DMA or the SPI wire was active
before and after decode. `1/0` means it completed during decode.
Compare idle and active rows of the
same pair. The benchmark borrows the display and writes a black band.

Repeat with `CC35_LZ4_FAST=1` and `=2` using the same band. Upload and select
the same pack again after each flash if it is absent. Repeat with the real
pack to judge the decoder on the intended content.

With the synthetic pack still retained, select `ASSET SRC flash` and run
`MEM BENCH` again. Reselect `ASSET SRC psram` and play `v_motion`. The
retained clip should still play all 150 frames without error.

## 2. Check pixels and probe HDR32

For the host8 and host16dmem builds, send `LV PAUSE`, then
`LCD VIDEO TEST`. Require `VP1 OK` and identical vertical red, green,
blue, white and black bars with no recurring stripes, shifted rows,
alternating zero pixels or wrong colors. Confirm that the normal
LVGL scene works after `LV RESUME` and `LCD STATS` shows no new errors.
Leave the LVGL UI paused while inspecting the pattern.

Build with `CC35_VIDEO_XFER=hdr32` and run `LV PAUSE`, `LCD VIDEO TEST`,
then `LCD HDR32 4` and `LCD HDR32 32`. The pixel test uses host8 and
provides a color reference. The probe writes the CPU test on row 0
and the DMA test on row 1. For offset 0, the expected bytes are
`f8 00 00 1f` (red, blue). At offset 4 expect `07 e0 f8 00`
(green, red), then the pattern repeats. Check the pixels or capture
CS, DC, SCLK and MOSI. You can lower `LCD SPEED` for the first capture
and repeat at 40 MHz. Each CPU and DMA row in the output should have
`rx_frames=4`, `error=0` and no `HDRIGN` or RX overflow. The
`sta_before` and `sta_after` snapshots expose the FIFO empty/full
flags. Capture `hdr` and `ris` even on failure. Send `LCD VIDEO TEST`
and `LV RESUME` afterwards to confirm the SPI and DMA state recovered.

A passing isolated probe establishes the byte order and single-write
behavior. Streaming still needs evidence of four free FIFO slots at
each DMA write and no header commit/gating interference during a full
band. Leave hdr32 out of performance comparisons until then.

## 3. Profile one play per variant

Change one column at a time. After each flash check `BENCH INFO`, upload
the pack as needed and select PSRAM. Run `ASSET PLAY v_motion`
(or `ASSET PLAY v_real` after loading the real pack), then `SYS CPU`
and `LCD STATS`. Use `SYS RESET` before each play.

| Build | Extra flag over the common settings | Expected change in output |
|---|---|---|
| Stock | Defaults | `video_xfer=host8`, `lz4_fast=0`, `video_prefetch=0` |
| Bundled O2 | `CC35_LZ4_FAST=1` | `lz4_fast=1`, compare LZ4 timings |
| Custom | `CC35_LZ4_FAST=2` | `lz4_fast=2`, compare LZ4 timings |
| CPU prefetch | `CC35_VIDEO_PREFETCH=cpu` | `cpu_copies>0`, `udma_hits=0` |
| uDMA prefetch | `CC35_VIDEO_PREFETCH=udma` | `udma_hits>0` for fitting bands, `quarantined=0`. Record fallbacks, including any during OTA |
| 16-bit host | `CC35_VIDEO_XFER=host16dmem` | `swap_us_avg>0` and matching pixels. Compare swap plus decode against host8 |
| Header probe | `CC35_VIDEO_XFER=hdr32` | `ASSET XFER hdr32=probe-only effective=host8` |
| Candidate | Best-supported decoder, prefetch and transfer flags together | Same success checks, with phase timings from the combined build |

Each five-second no-audio play should report `ASSET PLAY ... frames=150
errors=0`, `ASSET VP1 frames=150` with the per-frame average/max
timings in microseconds, and `ASSET OK`. Watch for gaps and artifacts.
For uDMA, an oversized band, a denied NS job or a timeout can fall back
to CPU playback. Capture `ASSET PREFETCH` even if playback looks normal.
If the NS bank is quarantined, record the counters and reset before
the next uDMA run.

## 4. Compare stock and the candidate in B2 and T1

Set `$candidate` to the best combination measured above. This example
uses the bundled O2 build as the candidate. Both arms keep V5 and
profiling enabled. Preview with `--dry-run` and close the UART terminal
before the live run.

```powershell
$candidate = 'CC35_LZ4_FAST=1 CC35_VIDEO_PREFETCH=0 CC35_VIDEO_XFER=host8'
$common = 'CC35_SIV_OTA=1 CC35_MEDIA_PRIO=2 CC35_VIDEO_PROFILE=1'
python -B tools/bench_ab.py --session vp1-synthetic --serial LS4205DO --port COM17 --credentials build/wifi-tira.json --variant "A=$common" --variant "B=$common $candidate" --order A B A --scenarios B2 T1 --caps 250 --runs 1 --window 20 --siv build/bench/vp1-payload/verify-product.siv --pack build/vp1-synthetic.bin --clip v_motion
python -B tools/bench_ab.py --session vp1-real --serial LS4205DO --port COM17 --credentials build/wifi-tira.json --variant "A=$common" --variant "B=$common $candidate" --order A B A --scenarios B2 T1 --caps 250 --runs 1 --window 20 --siv build/bench/vp1-payload/verify-product.siv --pack build/vp1-real.bin --clip v_real
python -B tools/bench_compare.py build/bench/vp1-synthetic/01-A build/bench/vp1-synthetic/02-B build/bench/vp1-synthetic/03-A --out build/bench/vp1-synthetic/head-to-head.md
python -B tools/bench_compare.py build/bench/vp1-real/01-A build/bench/vp1-real/02-B build/bench/vp1-real/03-A --out build/bench/vp1-real/head-to-head.md
```

Expect six B2/T1 scenario windows for each pack across the three steps.
Check the VP1 timing tables and compare the repeated A steps for drift.
Record player CPU, decode, handoff, SPI wait, swap and prefetch timings,
gap p99, gaps over 50 ms, and T1 verify throughput. Aim for at least
29 fps in each one-second sample, p99 at most 40 ms, zero gaps over
66.667 ms and at least 125 KB/s verify throughput. Check that fan RPM
has settled before accepting the deviation figure.

Allow about 15–25 minutes for the two A/B/A sessions with warm builds
and stable Wi-Fi. Allow another 10–20 minutes for the single-flag
builds, probes and plays.

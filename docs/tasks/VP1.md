# Task VP1: Video pipeline phase 1. Profile decode, faster LZ4, prefetch, and the transfer path (16-bit from DMEM, TXFHDR32)

**Starting point:** latest commit. You run in a git worktree and you're the only agent editing it. Read first:

- `AGENTS.md` (all rules, especially 7: CC35xx memory rules)
- `docs/benchmark-experiments.md`: the D9b A/B/A results, the per-task CPU table and the optimization backlog
- `docs/assets.md` (pack format: per-band SKIP / LZ4 / RAW, 8 bands of 240×34 RGB565 stored high byte first), `docs/hardware-profile.md`, `docs/firmware.md` (LCD paths, `dtcm8s`, `.dtcm_dma` VIDEO bands), `docs/chip-limits.md`
- Code: `platform/cc35xx/asset_player.c`, `assets/asset_pack.c` (LZ4 call), `assets/asset_playback*`, `platform/cc35xx/lcd_buffers.{c,h}`, `platform/cc35xx/st7789*.c`, `platform/cc35xx/sys_stats.c`, `firmware/cc35xx/makefile` (`LVGL_OPT ?= -Oz` builds `third_party/lvgl` including `src/libs/lz4/lz4.c`), `tools/assetpack.py`, `tools/benchrun.py`, `tools/bench_ab.py`
- **doom_cc35 reference (read-only):** `C:/Users/ido42/Documents/Repos/doom_cc35/docs/udma.md` (non-secure uDMA bank `UDNS*`, PSRAM or DMEM to SPI1, 8/16-bit peripheral width, cache flush under `HwiP_disable`, ownership, abort/restore, phase D architecture) and `platform/cc35xx/lcd_udma.c`, `lcd_udma_job.c`, `lcd_memory_bench.c`, `docs/chip-limits.md` #1–#2

## Why

Video costs about 33–35% CPU at 30 fps. That's almost all LZ4 decode: 10.6 ms per frame for about 106 KB of output, roughly 10 MB/s. The owner wants it cheaper so OTA, UI and audio interfere less. Constraints and facts from the owner and doom_cc35:

- **SPI1 tops out at 40 MHz** (owner): the wire time of a full frame, about 23 ms, can't shrink. Only the CPU and bus side can.
- **SPI1 frames are 4–16 bits in controller mode** (TRM SWRU626 18.1, 18.3.x; `TXDATA` bits 15:0, one frame per write). 32-bit *wire* frames aren't possible. SCLK = 80 MHz / ((1 + PRESC) × 2 × (1 + SCR)), so 40 MHz is the maximum (TRM 18.3.1).
- **16-bit host DMA is broken from DTCM only** (AGENTS rule 7). **From DMEM it works** (owner, 2026-11-27). 8-bit and 32-bit host DMA from DTCM work. Today: host DMA, 8-bit SPI frames, from two DTCM band buffers.
- **Lead to test: `TXFHDR32` (SPI offset 0x120).** The TRM describes `TXFHDR32/24/16/8` as writing 4/3/2/1 bytes of "header data" into the TX FIFO in one access, for atomic header updates when the SPI serves an external controller, with `TXFHDRC` (CSGATE/HDRCMT/HDRIGN/HDREN) control (TRM 18.3, 18.6.18–18.6.22). If a 32-bit write there pushes four 8-bit frames in controller mode, a **32-bit host DMA from DTCM** can feed four frames per bus write, giving 4× fewer DMA beats without wide wire frames. Unknowns: controller-mode behaviour, byte order within the word, the CS gating side effects, and FIFO overflow: the TX DMA request is "FIFO not FULL" (18.3.2.1), so a 4-byte write may need `IFLS.TXSEL` thresholds (1/4, 1/2, 3/4) or another guard. The FIFO is 8×32 internally, organized as 32×8-bit when DSS ≤ 8.
- **Two DMA engines.** Host DMA can't reach PSRAM or flash; **only the uDMA reaches the xSPI** (PSRAM). The non-secure uDMA bank reads PSRAM or DMEM (`0x28000db0..0x2807ffff`), **not DTCM**, and writes SPI1 at 8 or 16 bits. It runs **one job at a time across both banks**, shared with SDK secure jobs (flash/XMEM, and the stock Wi-Fi HIF; our default `CC35_WIFI_BOUNCE_CPU=1` keeps Wi-Fi off it). doom's accepted "phase D" streamed DMEM ping-pong chunks to SPI1 with the uDMA.
- Owner's idea: let the uDMA copy compressed data out of PSRAM so the CPU doesn't stall on it. Owner's goal for 32-bit: fewer DMA bus beats, freeing the bus earlier so the decoder runs with less contention.

## Boundaries

- No git writes, no hardware, COM ports, flashing, probe or network. Never open `secrets/`. `third_party/` (including LVGL's `lz4.c`), doom_cc35 and `C:/ti` are read-only. Copy and adapt from doom, never edit it. AGENTS rule 9.
- Every change is behind a build flag with today's behaviour as the default, so `tools/bench_ab.py` can A/B it. Report image, DMEM, DTCM and PSRAM deltas per flag. The default product must still pass its 64 KiB headroom audit (it has about 380 B to spare). Keep default-off code out of the default build, or make it small.
- Don't change the pack format in this task. That's phase 2 (VP2). Any byte-order swap for 16-bit frames happens at runtime or as an assetpack option that doesn't change the format version.
- No printing in per-frame or per-band paths. Counters and stats are printed on request.

## Deliverables

### 1. Decode profiling (measure before optimizing)

- Per play, appended to `ASSET PLAY` (or a `ASSET PROFILE` command after a play), per frame averages and maxima of: LZ4 decode µs, SKIP/RAW handling, band handoff/wait for the DMA, SPI wait, and pacing sleep. Use the existing `prof_cycles` clock.
- A `MEM BENCH` style console command (adapt doom `lcd_memory_bench.c`). It reports read and write MB/s for DTCM, DMEM and PSRAM, cold and warm, and **LZ4 decode MB/s of a real band from each source memory into DTCM and into DMEM**, with and without a concurrent SPI DMA running from the other band buffer. This answers whether the DMA steals CPU cycles, and how much PSRAM reads cost the decoder.

### 2. Faster LZ4 (flag `CC35_LZ4_FAST`)

- First, cheapest: build LVGL's `lz4.c` (or just the decode path) at `-O2`/`-O3` instead of `-Oz` and measure. If the flash cost is small, that alone may be the win.
- Second: our own LZ4 block decoder in `assets/` (not in `third_party`), tuned for Cortex-M33: unaligned 32-bit loads and stores (supported), 8/16-byte literal copies, overlap-safe match copies with fast paths for offset ≥ 8 and the common small offsets, and safe bounds (it must reject malformed input exactly like `LZ4_decompress_safe`). Host tests: byte-identical output to the reference on all test packs and on fuzzed/malformed blocks. Place hot code in RAM only if the measurement shows a gain and the memory budget allows it (report it).

### 3. Compressed-data prefetch (flag `CC35_VIDEO_PREFETCH=0|cpu|udma`)

- Bring band N+1's compressed bytes from PSRAM into a small DMEM buffer while band N decodes.
- `udma`: the non-secure uDMA bank, PSRAM to DMEM. **First establish from the TRM/SDK/doom notes whether the NS bank supports memory-to-memory** (doom used memory to peripheral, `JDIR=0`). If it can't, say so and implement only `cpu` (a control that shows the cost of the PSRAM stall alone).
- Cache: the pack is written through the D-cache (`POST /pack`). It must be flushed once after upload, under `HwiP_disable` (chip-limits: `DCacheFlush` with Wi-Fi active hung the board when interrupts were on). No per-band flush of read-only data.
- uDMA ownership: one job at a time, shared with SDK secure jobs. Bounded waits, abort/restore as in doom, a fallback to the CPU path counted in stats, never a hang.

### 4. Transfer path (flag `CC35_VIDEO_XFER=host8|host16dmem|hdr32`)

- `host8`: today (host DMA, 8-bit frames, byte writes to `TXDATA`, DTCM bands).
- `host16dmem`: host DMA, **16-bit SPI frames, band buffers in DMEM** (works per the owner), giving half the DMA beats. 16-bit frames send each halfword MSB first, while the pack stores RGB565 high byte first. Either swap at decode (`REV16`, cost measured) or add an assetpack option that emits native-order halfwords, as a pack-header variant flag without a format version change. Pick one and justify it. Decoding into DMEM (80 MHz) instead of DTCM (160 MHz) may cost more than the transfer saves; item 1's numbers decide. Find DMEM room for two 16,320 B bands, or share existing DMEM buffers safely, and report it. Add a pixel check to the handoff.
- `hdr32`: host DMA with **32-bit elements from the DTCM band buffers into `TXFHDR32`**, SPI still at 8-bit frames. First a console probe, `LCD HDR32 <bytes>`: it writes a known pattern through `TXFHDR32` by CPU and then by DMA. It reports the FIFO level and status after each write and any overflow or `TXFHDRC` flags. The handoff has the owner confirm on screen, or with a logic analyser, that the 4 bytes leave in the expected order. Then the band path, if the probe passes:
  - byte order handled for free if possible (pack bytes already in the order the FIFO emits; otherwise a per-word `REV` in the decoder, cost measured);
  - FIFO overflow prevented (`IFLS.TXSEL`, DMA burst/arbitration settings, or a documented reason it can't overflow);
  - SDK SPI/DMA state restored for LVGL and commands.

  If the TRM/SDK show it can't work in controller mode, say so with references and stop there.
- **Not in this task:** 16-bit host DMA from DTCM (broken) and uDMA from DMEM to SPI1 (doom phase D; the owner hasn't chosen it).

### 5. Real-content clip (tool only)

- `tools/assetpack.py build` gains per-entry `--denoise <hqdn3d args>`, `--bits 4|5|6` (round each channel before RGB565 conversion; clamp, so 255 never wraps) and `--crop-x <0..1>` (horizontal crop position for wide sources). Host test on a generated clip.
- Document building the owner's 4-bit benchmark clip from a local file, without committing it: `video_From31s_to.mp4` in the repo root, first 5 s, `--bits 4 --denoise 6:4:9:7`, 30 fps. Measured on the host, that's about 0.84 MB/s. Media files are git-ignored (`media/`, `*.mp4`).

### 6. Bench integration and docs

- `BENCH INFO` reports every new flag. `bench_ab.py` accepts and checks them. `benchrun`/`bench_compare` show the new per-frame decode and transfer timings.
- `docs/benchmark-experiments.md`: a "VP1" section with the measurement plan, flag table and an empty result table. `docs/hardware-profile.md`, `docs/assets.md` updated. `docs/chip-limits.md` and `docs/software-limitations.md` entries for any new chip or SDK limit or workaround (AGENTS rules 10 and 11).
- `docs/tasks/VP1-board-handoff.md`: the board steps, in order:
  1. `MEM BENCH`.
  2. The `LCD HDR32` probe, and a pixel check for every transfer mode.
  3. One play per flag combination of interest, with expected outputs.
  4. A `bench_ab.py` session: baseline vs the best combination, B2 and T1 at 250 KB/s, with the synthetic clip and the 4-bit real clip.

## Acceptance criteria

- [ ] `scripts/check.ps1` passes with the new host tests (LZ4 decoder equivalence and fuzz, assetpack options)
- [ ] Unsigned links with 0 project warnings for: default product, `CC35_SIV_OTA=1`, each new flag value on top of `CC35_SIV_OTA=1`, and lite B. Memory deltas per flag. The default product's estimated signed size stays within its 64 KiB headroom (state the estimate)
- [ ] Offline evidence that the NS uDMA can or can't do PSRAM to DMEM, with references
- [ ] `bench_ab.py --dry-run` with the new variants

## Final message format

1. Files changed
2. Design: profiling points, LZ4 decoder choices, prefetch and uDMA ownership, transfer modes and byte order, memory placement
3. Numbers: builds per flag (image, DMEM, DTCM, PSRAM deltas), host LZ4 decode speed and equivalence results
4. Commands run with results
5. Board steps (or point to the handoff) and expected run time
6. Risks, not verified, follow-ups for VP2

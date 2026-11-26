# X2 board test results (2026-11-22)

Task: X2 pack store on external SPI0 NOR flash, hardware test per `docs/tasks/X2-board-handoff.md` and `docs/firmware.md` § "X2 board procedure".

## Setup

- Board: LP-EM-CC35X1ET #2X with PSRAM, W25Q12PWSSIM (`jedec=ef8018`, 16 MiB) on SPI0, 40 MHz flash clock during streaming.
- Probe: XDS110 serial LS4205DO, console COM8 (aux COM9), 115200 baud, `tools/console.py`; uploads with `tools/packload.py`.
- This PC has no TI toolchain (only TI Clang 4.0.2/5.1, SDK 8.41, SysConfig up to 1.26). The X2 image was **built on the main PC** and flashed here from `x2_flash_bundle` (prebuilt `build/fw` plus `x2_flash_retarget.py`, which rewrites the absolute paths in `tool_settings.json`), through the normal `scripts/flash.ps1 -Serial LS4205DO`. No code was changed.
- Packs copied from `x2_packs/`; sizes and SHA-256 match `x2_packs.sha256`.
- Open X1 item (second pattern, erase-to-ff) was run first on the X1 image: PASS, recorded in `docs/x1-board-results.md`.

## Verdict

| Step | Result |
|---|---|
| 0 X2 image | PASS (`capacity=7008192`, `ring_bytes=1048576`) |
| 1 Regression | PASS |
| 2 Upload, 1 Mbaud, then 2/3/4 Mbaud | PASS, `naks=0` at every rate; rate flat above 2 Mbaud |
| 3 Persistence | PASS |
| 4 Streaming | m15 PASS, m20 PASS (counters and owner's panel check), m30 does **not** hold 30 fps (24.6 fps, measurement only) |
| 5 Interruption | PASS for the host-killed variant; USB cable pull not done |
| 6 Power cycle | PASS (owner unplugged and replugged USB; pack valid, `crc=ok`, plays) |

Nothing failed that needs a fix on the X2 path. The m30 result and two observations below are for the owner (possible X2b).

## Results by step

### Step 0: image

After flashing, `ASSET LIST` shows `capacity=7008192 ... ring_bytes=1048576`. `MEM`: `console_stack_free_min=1336/4096`. `XF INFO present=1 jedec=ef8018 ... hz=20000000`.

### Step 1: regression on the built-in pack

`ASSET PLAY v_motion 5`: `src=store frames=30 achieved_fps=29.999 late=0 decode_us_avg=9738 spi_wait_us/frame=12286 errors=0 idle_pct=66`. Same as X1 (29.999, 12.3 ms).
`LCD DMA STATUS unexpected=0 failed=0 canceled=0`, `LCD DMA SLOTS first=0 second=5`, `LCD TIMEOUTS count=0`, `XF STATUS retries=0 failed=0 timeouts=0`.
`MEM console_stack_free_min=1336` (limit: above 512).

### Step 2: uploads

All with `dest=xflash`, all `naks=0 xflash_valid=1`.

| Pack | Baud | Elapsed | Host KB/s | program_ms | erase_ms | verify_ms | seq |
|---|---|---|---|---|---|---|---|
| m15 (11,716,034 B) | 1M | 212.7 s | 55.1 | 15444 | 3166 | 9458 | 1 |
| m20 (11,260,004 B) | 1M | 217.3 s | 51.8 | 14898 | 14977 | 9090 | 2 |
| m30 (10,625,664 B) | 2M | 178.6 s | 59.5 | 14090 | 14039 | 8577 | 3 |
| m30 | 3M | 178.4 s | 59.6 | 14088 | 14058 | 8573 | 4 |
| m30 | 4M | 178.6 s | 59.5 | 14090 | 14162 | 8578 | 5 |

- Listing after m15: `src=xflash seq=1 bytes=11716034 entries=1 ... xflash_capacity=16773120`, `m15 type=VIDEO 240x240 frames=225 fps=15/1 ... skip/lz4/raw/adpcm=0/1800/0/0`. Matches the expected line.
- 2, 3 and 4 Mbaud are all clean, but the host rate does not rise (59.5, 59.6, 59.5 KB/s). Baud is not the limit above 2 Mbaud. Program+erase+verify is only about 37 s of the 178 s, so the transfer itself runs at roughly 75 KB/s, far below the line rate. The limit is probably the host/board chunk and ack protocol. Not investigated. Keeping 1 Mbaud as the default is safe; 2 Mbaud saves about 35 s.
- The m15 erase (3.2 s) is short because the chip only held the 62 kB of X1 test data; the later uploads erase the previous 11 MB pack (14-15 s).
- m30 was not uploaded at 1 Mbaud, so there is no same-pack 1 Mbaud comparison.

### Step 3: persistence (m15)

After `SYS RESET`, `ASSET SRC xflash` and `ASSET LIST` show the same pack (`seq=1 bytes=11716034`). `ASSET VERIFY`: `crc=ok bytes=11716034 pack_crc=c057e1b5 verify_ms=5030 KB/s=2329`. The 5-8 s estimate holds.
Note: the post-reset console shows only `SYS RESET OK`, no boot banner (same as in the X1 run). The boot is not slow; the commands answer normally right after.

### Step 4: streaming

| | m15 | m20 | m30 |
|---|---|---|---|
| target fps | 15 | 20 | 30 |
| achieved fps | 14.999 (15.000 in the loop) | 19.999 | **24.612** |
| late | 0 | 0 | **539 of 540** |
| underruns / stall_us_max | 0 / 0 | 0 / 0 | 0 / 0 |
| errors | 0 | 0 | 0 |
| decode_us avg / max | 25365 / 28666 | 29975 / 35070 | **36857 / 39382** |
| spi_wait_us/frame | 4333 | 3420 | 3282 |
| compressed bytes/frame | 51974 | 56203 | 58934 |
| flash_kbs / need | 2615 / 754 | 2181 / 1113 | 1636 / 1435 |
| prefill_ms | 166 | 163 | 160 |
| idle_pct | 49 | 25 | 7 |
| ring_slots / xf_hz | 8 / 40 MHz | 8 / 40 MHz | 8 / 40 MHz |

- m15 loop (`ASSET PLAY m15 3`, 675 frames, 45 s): 15.000 fps, `late=0 underruns=0 errors=0`, so the loop is seamless in the counters. The owner reported the panel "looked good" during m15 playback; a gap at the loop point was not asked about separately.
- After every run: `LCD TIMEOUTS count=0`, `LCD DMA STATUS unexpected=0 failed=0 canceled=0`, `XF STATUS retries=0 failed=0 timeouts=0 guard_waits=0`. After m30: `jobs=188239 completed=188238` (one job still in flight when the snapshot was taken, none failed or canceled).
- **m30 is decode-bound, not flash-bound.** The decode averages 36.9 ms against a 33.3 ms frame (the spec estimated about 26 ms). `underruns=0` and `stall_us_max=0` show the flash always kept ahead of the decoder; `idle_pct=7`. Playback is the decode rate, 24.6 fps, with every frame late. Flash read speed (1636 kB/s) is above the 1435 kB/s needed.
- Decode time scales with compressed bytes per frame (m15 25.4 ms at 52 kB, m20 30.0 ms at 56 kB, m30 36.9 ms at 59 kB), so a lower m30 bitrate or faster decode path would be the X2b levers.
- Panel (owner): m15 looked good. m20 looked ok on a second, watched run (the first watched run was missed). That run: m20 re-uploaded at 2 Mbaud (`naks=0 seq=8`, 189 s), then `ASSET PLAY m20 3`: `achieved_fps=20.000 late=0 errors=0 underruns=0 stall_us_max=0 flash_kbs=2195`, `LCD TIMEOUTS count=0`, `XF STATUS retries=0 failed=0 timeouts=0`. Logs: `step4-m20-watched.log`, `step4-m20-watched2.log`. m30: not watched (measurement only).
- FPS overlay: `LV PERF 1` is accepted (`LV OK`) but nothing is drawn during `ASSET PLAY`. The owner asked to add it later.

### Step 5: interruption (host side killed, board powered)

`packload.py` for m20 was killed after about 90 s. The board stayed powered, so the owner's USB cable pull was **not** done. I was not connected to the console during the 5 s timeout, so the `ASSET DONE 3 ... reason=incomplete` line was not captured.
Afterwards:
- `ASSET XINFO ... store=interrupted_upload`
- `ASSET SRC xflash refused reason=interrupted_upload`
- `ASSET SRC flash` then `ASSET PLAY v_motion 5`: `src=builtin achieved_fps=29.999 late=0 errors=0`
- `LCD TIMEOUTS count=0`, `XF STATUS retries=0 failed=0 timeouts=0`

Observation: right after the kill, the first `console.py` call crashed with `UnicodeEncodeError` on a stray byte (`\x85`) in the board's output. This is the Windows cp1252 console in `tools/console.py`; setting `PYTHONIOENCODING=utf-8:replace` avoids it. Not a board fault.

### Step 6: power cycle

PASS. m15 was uploaded again (`naks=0 xflash_valid=1 seq=7`, 226 s at 1 Mbaud, `pack_crc=c057e1b5` as in the first m15 upload, so a valid pack can be written after the interrupted upload). The owner then unplugged and replugged the USB cable. Afterwards:
- `ASSET XINFO ... store=valid bytes=11716034 pack_crc=c057e1b5 seq=7 entries=1`
- `ASSET SRC xflash`, `ASSET LIST`: same m15 pack
- `ASSET VERIFY crc=ok verify_ms=5029 KB/s=2329`
- `ASSET PLAY m15 src=xflash achieved_fps=14.999 late=0 errors=0 underruns=0 stall_us_max=0 flash_kbs=2614`
- `LCD TIMEOUTS count=0`, `XF STATUS retries=0 failed=0 timeouts=0`
- `MEM console_stack_free_min=1288/4096` (limit: above 512; it was 1336 at boot and stayed at 1288 through steps 2-6)

Log: `build/x2-board/step6-power-cycle.log`.

## Notes for the owner (nothing fixed, would be task X2b)

1. m30 does not hold 30 fps: decode-bound at 36.9 ms per frame (see step 4).
2. Upload rate does not improve above 2 Mbaud (see step 2).
3. `tools/console.py` raises `UnicodeEncodeError` when the board sends a byte outside cp1252; it needs `errors='replace'` on the print.
4. `ASSET PLAY` draws no FPS overlay (`LV PERF 1` has no effect on the video).
5. After `SYS RESET` the boot banner is not captured by the console tool (also noted in X1).
6. Nothing new for `docs/chip-limits.md` or `docs/software-limitations.md`.

## Not done

- `docs/ROADMAP.md` and `docs/firmware.md` were **not** updated: the handoff says to do that only if the owner commits from this PC.
- Wi-Fi was not used.

---

# Appendix: raw console logs

Raw logs are in `build/x2-board/` (git-ignored): `step0-*.log`, `x1-close.log`, `step1-regression.log`, `step2-*.log`, `step3-persistence.log`, `step4-*.log`, `step5-*.log`, `step6-*.log`, `overlay.log`.

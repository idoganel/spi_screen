# F2/F2b firmware: built, host-measured; board confirmation pending

## Product asset-pack LZ4

Product playback defaults to the custom block decoder (`CC35_LZ4_FAST=2`).
Use `CC35_LZ4_FAST=0` for the bundled baseline or `CC35_LZ4_FAST=1` for the
bundled codec built at `-O2`. Check the effective value with `BENCH INFO`
(`lz4_fast=`). The lite firmware has no asset-pack LZ4 decoder. The Windows
simulator and asset encoder use the bundled codec.

## X2: video packs on the external flash, UART upload and streaming playback

Offline implementation (host tests, both firmware variants build with 0 warnings and pass
`tools/fw_audit.py`); **no board measurement yet**. Design and numbers:
[assets.md](assets.md#x2-external-flash-packs-uart-upload-and-streaming-playback). Needs the X1
wiring and a flash fitted; without one every xflash command refuses with `reason=absent`.

`CC35_XFLASH=0` omits all of it: `asset_xflash.c`, `asset_xpack.c`, `asset_xstore.c`,
`asset_stream.c`, the `.asset_ring` section and the producer task are not linked (the audit
checks that), the PSRAM pack capacity is exactly the pre-X2 value, and the xflash words of
the console refuse (`ASSET SRC xflash refused reason=CC35_XFLASH=0`,
`ASSET LOAD ... xflash refused reason=CC35_XFLASH=0`, `ASSET VERIFY refused ...`,
`ASSET XINFO present=0 reason=CC35_XFLASH=0`).

| Command | Output / constraints |
|---|---|
| `ASSET XINFO` | `ASSET XINFO present=1 jedec= name= device_bytes= limited= capacity= hz= store=valid\|none\|interrupted_upload\|<reason> [bytes= pack_crc= seq= entries= selected=]`. The host loader asks this for the capacity |
| `ASSET SRC xflash` | Opens the store (envelope + pack header + manifest checks, no payload read). Failure: `ASSET SRC xflash refused reason=<absent\|none\|interrupted_upload\|magic\|version\|header_crc\|size\|pack_header\|pack_manifest\|read> [detail=<pack error>]`, then `ASSET ERROR ...`; the previous source stays. `ASSET SRC flash\|psram` deselects it |
| `ASSET LIST` | With xflash selected: `ASSET LIST src=xflash restored=0 seq= bytes= entries= psram_base= capacity= valid= anim_errors= store_capacity= ring_bytes= xflash_capacity=` and one line per entry in the usual format (descriptor tables are read in windows). Every source's LIST now also prints `ring_bytes=` |
| `ASSET PLAY <id> [loops=1] [noaudio]` | Streams a VIDEO from the selected store (see below). `noaudio` plays only the video of a pack that has an `<id>_audio` entry (no audio task; the "video + update" demo), also from xflash, where the audio pack is otherwise refused. `ASSET PLAY <id> src=xflash error=not_found\|not_video\|unsupported reason=audio_on_xflash` for the clear refusals |
| `ASSET VERIFY` | Whole-pack CRC against the envelope: `ASSET VERIFY crc=ok bytes= pack_crc= seq= entries= verify_ms= KB/s= xf_hz=` or `ASSET VERIFY crc=fail reason=<crc\|read\|...>`. Works on the store whether or not it is selected |
| `ASSET LOAD <bytes> <crc32hex> [baud=1000000] xflash` | UART upload straight into the store, same protocol as before; ends with `ASSET DONE ... dest=xflash xflash_valid=1 program_ms= erase_ms= verify_ms= entries= seq= xf_hz=`. Refusals before the baud switch: `ASSET LOAD xflash refused reason=<absent\|busy\|size capacity=<n>\|erase\|...>` |
| `XF ...` | While an xflash upload or a stream runs everything except `XF STATUS` answers `XF error=busy`; `ASSET LOAD ... xflash` and `ASSET PLAY` on xflash refuse with `reason=busy` while `XF BENCH` runs |

The three xflash commands that move much data (`LOAD`, `VERIFY`, `PLAY`) raise SPI0 to 40 MHz
for their duration and restore the previous `XF CLK` value; the 20 MHz probe default is too
slow for a detailed 20 FPS clip (X1: 1.49 MB/s into PSRAM at 20 MHz, 2.24 MB/s at 40 MHz).
`LOAD` and `VERIFY` also borrow one LCD DMEM band (16,320 B) as the read window, so the
read-back pass is a direct DMA into DMEM (no bounce copy); `PLAY` and the others need no
window. A source change is invisible to the panel scene: ANIM/IMAGE entries and
`LV SCENE assets` use the mapped source (`ASSET SRC flash|psram`), never the xflash.

**Producer.** `xstream` task, priority 1 (the X1 bench task's), 3 KiB stack in DMEM, created
at the first stream. Per frame: one read of the 96-byte descriptor slice plus the next frame's
first descriptor, one read of the whole contiguous payload (up to 115,200 B), both through
`xflash_read_any` (4 KiB DMA jobs into the DMEM bounce, CPU copy into the PSRAM slot). It
sleeps on a counting semaphore of free slots, so it runs only when the consumer sleeps, waits
for SPI DMA or has finished a frame. **Consumer** = the PLAY loop: it waits on a counting
semaphore of ready slots (10 s guard), decodes with the code that plays a mapped pack, frees
the slot. No `printf` in either; the report is printed after playback.

Entry points added to the X1 driver, and why: none in the transfer code. The adapter uses
`xflash_read` (direct DMA into DMEM/DTCM; it returns `-6` for other memory before it touches
the bus, then the adapter falls back to `xflash_read_any` for PSRAM and the console stack),
`xflash_read_any`, `xflash_program`, `xflash_erase` (16 x 4 KiB when the part has no 64 KiB
opcode), `xflash_info` and `xflash_set_hz`. `xflash_console.c` gained
`xflash_exclusive_begin()/end()` so the XF console cannot interleave with a stream or an
upload (a bench started first blocks them instead).

### X2 board procedure (reviewer; nothing here has been run)

Build the packs (see assets.md) and the firmware (`scripts/build-fw.ps1`, default), flash,
and open the console at the [configured rate](#console-baud). Use the console port of your PC
(COM8 in the X1 run).

1. **Regression.** Boot. `ASSET LIST`, then `ASSET PLAY v_motion 5`.
   Expect `ASSET LIST src=builtin ... capacity=7008192 ... ring_bytes=1048576` (the PSRAM pack
   capacity is 1,048,576 B smaller than before, 8,056,768 -> 7,008,192) and
   `ASSET PLAY v_motion src=builtin frames=30 target_fps=30/1 achieved_fps=30.000 late=0 ...
   errors=0` (src is `store` if a P2 pack is saved). Also `MEM`: note `console_stack_free_min`.
2. **Upload.** Close the terminal, then
   `python -B tools/packload.py COM8 build/x2_m15.bin --dest xflash`.
   Expect `ASSET DONE 0 bytes=11716034 crc=<hex> elapsed_us=... KB/s=... naks=0 dest=xflash
   xflash_valid=1 program_ms=... erase_ms=... verify_ms=... entries=1 seq=1 xf_hz=40000000`
   and `Host achieved ... KB/s`. Estimates (not measurements): program ~31 s (383 kB/s),
   erase ~15 s (180 blocks x 81 ms), verify ~7 s (3.4 MB/s read plus three CRC passes),
   total at 1 Mbaud about 170-200 s. To compare with that estimate, use a 115200 console build
   and start packload with `--console-baud 115200`. Then in the console: `ASSET SRC xflash`, `ASSET LIST`,
   expect `src=xflash ... seq=1 bytes=11716034 entries=1 ... xflash_capacity=16773120` and
   `m15 type=VIDEO 240x240 frames=225 fps=15/1 format=1 version=1 packed=11715922
   raw=25920000 payload=11694322 skip/lz4/raw/adpcm=0/.../.../0`. Repeat with `--baud
   2000000`, `3000000`, `4000000` on `build/x2_m30.bin` (10,625,664 B): `naks` should stay 0
   and the host rate should rise until the XDS110 saturates. All those requests use 4 Mbaud
   with the default console build.
3. **Persistence.** `SYS RESET`; no boot delay from the store (boot does not read it).
   `ASSET SRC xflash`, `ASSET LIST`: same pack. `ASSET VERIFY`: expect `crc=ok` and about 5-8 s.
4. **Streaming.** `ASSET PLAY m15`, `ASSET PLAY m20`, `ASSET PLAY m30` (re-upload m20/m30 or
   keep the last one uploaded; the store holds one pack), each followed by `LCD DMA STATUS`,
   `LCD TIMEOUTS`, `XF STATUS`.
   Expect for m15 and m20 `src=xflash ... achieved_fps=15.000|20.000 late=0 ... errors=0
   underruns=0 stall_us_max=0 prefill_ms=200-400 flash_kbs=~2000 flash_need_kbs=~780|~1130
   ring_slots=8 xf_hz=40000000`, `LCD TIMEOUTS count=0`, `LCD DMA STATUS ... unexpected=0
   failed=0 canceled=0`, `XF STATUS ... retries=0 failed=0 timeouts=0`. m30 is the limit test
   (needs ~1.77 MB/s and a ~26 ms decode in a 33.3 ms frame): record `late`, `underruns`,
   `decode_us_avg`, `flash_kbs`, no pass/fail. Watch the panel for stale bands or corruption.
   `ASSET PLAY m15 3` checks the seamless loop (no gap, `late=0`).
5. **Interruption.** Start `python -B tools/packload.py COM8 build/x2_m20.bin --dest xflash`
   and pull the USB cable halfway. After reconnecting: `ASSET XINFO` -> `store=interrupted_upload`,
   `ASSET SRC xflash` -> `ASSET SRC xflash refused reason=interrupted_upload`, then
   `ASSET SRC flash`, `ASSET PLAY v_motion 5` still plays the built-in pack. (If only the host
   side is killed and the board stays powered, the board times out after 5 s with
   `ASSET DONE 3 ... xflash_valid=0 reason=incomplete`.)
6. **Power cycle** (owner). Upload `m15` again, unplug, replug, `ASSET SRC xflash`,
   `ASSET PLAY m15`: the pack is still there and plays.
   Also run `MEM` after steps 2-4: `console_stack_free_min` must stay above 512 B.

## X1: external SPI0 NOR (done on board #2X 2026-11-22; radio-load step pending)

`CC35_XFLASH=1` (default, validated literal 0/1) probes after LCD init,
before LVGL/Wi-Fi startup. `CC35_XFLASH=0` omits xflash/guard sources,
probe, help and command dispatch; SPI0 is never opened. The unused generated
instance remains. Build with `scripts/build-fw.ps1 -MakeVariables CC35_XFLASH=0`.
The no-chip path prints `XF PROBE present=0 jedec=ffffff` (or 000000), closes
SPI0 and does not wait for WIP. The owner must confirm boot overhead <~10 ms.

| Command | Output / constraints |
|---|---|
| `XF INFO` | `XF INFO present=1 jedec= name= bytes= limited= sfdp= sr1= sr2= sr3= hz= dma_tx=4 dma_rx=5` |
| `XF SFDP` | `XF DATA <hex-address> <hex>`: header/parameter headers and BFPT, 32 bytes per line |
| `XF READ <addr> [len]` | Same dump format; default 32, maximum 256 bytes |
| `XF ERASE <addr> 4k\|32k\|64k` | Aligned only; `XF ERASE ok ms=` or `XF ERASE error=` |
| `XF TEST <addr> <len> [seed]` | Address 4K-aligned, seed default 1; erases the covering 4K-rounded range, programs, verifies; `XF TEST ok len= erase_ms= prog_ms= prog_kbs= read_ms= read_kbs= errors=0` or `XF TEST error=mismatch addr= errors=1` |
| `XF BENCH <len> [repeat]` | Read-only from address zero; repeat default 1, 1..1024; background task prints `XF BENCH start len= repeat=`, then `XF BENCH len= dtcm_kbs= psram_kbs= jobs= retries= failed= hz= bounce_us= repeat=` |
| `XF CLK <hz>` | 1000000..40000000; reopen, report register-derived `XF CLK hz=` |
| `XF STATUS` | Lifetime transactions/jobs/bytes_read/bytes_programmed/erases/retries/failed/timeouts/guard_waits/guard_max_us/bounce_bytes/bounce_us |

Numbers are decimal or explicit `0x` hex. Commands are case-insensitive.
Absent-chip commands print `XF error=absent`. Bounds use the usable capacity;
above 16 MiB only the first 16 MiB is used (`limited=1`). SFDP density wins
over JEDEC; invalid/missing SFDP falls back to the capacity byte. The known
part table supplies names only. SFDP erase types must advertise the X1
three-byte opcodes 20/52/D8; unsupported types are refused, never chip-erased.
Four-byte-only devices are identified but have zero usable capacity.
No protection/status registers are changed: a protected chip may refuse writes.

Flash operations serialize on one mutex. Each CS window also takes the
shared SPI0 reset guard; LCD SDK open/close takes the same guard. A short
`SPI_transfer` sends the command/address/dummy bytes, then data jobs of at
most 16383 bytes follow **without raising GPIO CS**. This keeps RX draining
SDK-owned and avoids another polled register implementation. The SDK itself
polls jobs below its configured DMA threshold. All frames are eight bits.
Reads retry once after SDK failures/cancels; no program/erase retry hides an
uncertain write. Page programs are split at 256 bytes and CPU-stage into
internal RAM. WIP deadlines: program 10 ms, 4K 750 ms, 32K 2.5 s, 64K 4 s;
erase polling delays one RTOS tick and releases the reset guard each poll.
The SDK blocking transfer deadline is 250 ms, converted to ClockP ticks
(132 ms worst job at 1 MHz). SDK internal polling/cancel loops retain their
own limitations ([software-limitations #15](software-limitations.md#15-spi0-reset-guard-for-the-second-spi-bus-x1)).

`xflash_read` rejects destinations outside linker-defined DTCM/DMEM.
`xflash_read_any` uses one 4 KiB internal buffer and CPU copies, measuring
copy time in `bounce_us` and volume in `bounce_bytes`. Short command/ID/status
bytes also CPU-stage through two eight-byte DTCM arrays: the console task's
heap-allocated stack lives in PSRAM in Wi-Fi builds. Bench uses the boot
scratch PSRAM page documented in [hardware.md](hardware.md). Rates are decimal
kB/s and include command/job overhead; PSRAM rate includes the copy. Bench
reports counter deltas across both paths. It adds a 3072-byte DMEM task stack.
The PSRAM destination reuses the same 4 KiB scratch page and may stay cached;
its rate measures this bounce API path, not uncached streaming over a unique
1 MiB PSRAM range. No whole-cache flush is added to the transfer path.
The task is created lazily; other XF commands return `bench_busy` while it runs, except
`XF STATUS`, which snapshots counters without waiting for IO.

### Board results (2026-11-22, W25Q12PWSSIM)

Full logs: [x1-board-results.md](x1-board-results.md). Steps 1-6 of the
sequence below pass; step 6 (Wi-Fi + UDP load) is not run yet.

| Check | Result |
|---|---|
| `XF INFO` | `jedec=ef8018 name=W25Q128JW bytes=16777216 limited=0 sfdp=1 sr1=00 sr2=04 sr3=40` (name shared with W25Q128JW-IM; cosmetic) |
| `XF TEST 0 65536` | errors=0 at 1, 10, 20, 40 MHz; 40 MHz: erase 81 ms, program 383 kB/s, read 1,050 kB/s |
| `XF BENCH 1048576 4` | 20 MHz: 1,886 / 1,487 kB/s (DTCM / PSRAM); 40 MHz: 3,396 / 2,236 kB/s; retries/failed 0 |
| Bench during `ASSET PLAY v_motion 30` | video 30.000 fps, late=0 (alone: 30.000, late=0); decode avg 11.2 ms vs 9.7 ms, idle 53 % vs 67 %; flash 3,266 / 2,334 kB/s; 0 LCD timeouts, `LCD DMA SLOTS first=0 second=5` |
| Guards | misaligned `XF ERASE` refused (reported as `unsupported`, not an alignment error), `XF READ 16777216 1` → `range` |

The second bus works as intended: an 8 MiB flash read during playback costs
about 4 % of the idle flash rate and 1.5 ms of decode per frame, with no late
frames. PSRAM-bound reads reach 2.2 MB/s, about 8x the 270 kB/s that
`v_motion` needs (9,086 compressed B/frame at 30 fps).

Gaps: every `XF TEST` run used seed 1, so the erase was never proven by a
pattern change (re-programming identical data verifies even without an
erase); the boot `XF PROBE present=1` line was not captured on the test PC.

### Owner board sequence (not run by the implementation agent)

1. No chip: boot must print `XF PROBE present=0 jedec=ffffff` or `000000`.
   `XF INFO` -> `XF error=absent`; `LV RESUME`, `ASSET PLAY v_motion` must
   behave as before. Compare startup time with a `CC35_XFLASH=0` image.
2. Wire per hardware.md while powered down. Boot -> e.g.
   `XF PROBE present=1 jedec=ef6018 bytes=16777216 hz=20000000 ms=<measured>`.
   Run `XF INFO`, `XF SFDP`: expect matching ID/name/capacity, `limited=0`,
   `sfdp=1` for a valid BFPT, DMA 4/5, and SFDP signature `53464450`.
3. Run `XF CLK 1000000`, `XF TEST 0 65536`, `XF STATUS`. Repeat at 10000000,
   20000000 and 40000000. Expect actual clock output, `XF TEST ok len=65536
   ... errors=0`; no failed/retries/timeouts in this unloaded test. Read back
   with `XF READ 0 256`; `XF ERASE 1 4k` must refuse alignment, and
   `XF READ 16777216 1` must refuse the range on a 16 MiB chip.
4. `XF CLK 20000000`, `XF BENCH 1048576 4`; wait for final line. Repeat at
   40000000. Expect nonzero rates and `jobs=4096 retries=0 failed=0` per
   successful run (256 chunks * header/data * two paths * four repeats).
   `bounce_us` is measured, not predicted.
5. Capture playback alone: `ASSET PLAY av_motion 10`, `SYS`, `LCD DMA STATUS`,
   `LCD TIMEOUTS`. Then issue `XF BENCH 1048576 8` followed immediately by
   `ASSET PLAY av_motion 10`, and capture the same diagnostics plus
   `XF STATUS`. Existing ASSET PLAY blocks the console, so the background
   bench must be launched **first**. Expect a bench final line during
   playback, `jobs=8192 retries=0 failed=0`, no new LCD timeouts, and no
   material change in video late frames or wire rate against playback alone.
   Record both idle and concurrent flash rates. At least one final bench
   line must visibly overlap playback before declaring separate-bus success.
6. Join Wi-Fi before starting audio. Repeat step 5 under 1 MB/s UDP and
   collect `WIFI STATS` as well. The spec names `tools/radioload.py`, but that
   tool currently supplies HTTP/ping, **no UDP sender**. Use the reviewer's
   existing `python -B tools/udpblast.py <IP> 120 1000` (documented in
   m1c-dma-abort.md), alongside
   `python -B tools/radioload.py <IP> --duration 120 --ping --csv build/x1-radio.csv`.
   Expect priority `first=0 second=5` (`0x08050001` from the usual boot value),
   no LCD timeouts, bounded flash retries and zero terminal flash errors.
   `XF STATUS failed` counts failed *attempts*, including recovered ones;
   capture it with retries and the bench success/error line. SDK LCD A/B
   intentionally retains `first=0 second=1`; it is not the two-bus default.

Validation and fresh image/memory results are recorded in memory-map.md.

## M1d: TX-only LCD DMA (done on board #2X, 2026-11-20)

Default `CC35_LCD_DMA_SDK=0` drives only TX DMA for pixels. RXEN is never
set; RXOVF/DMARX stay masked. RX FIFO overflow is expected with unconnected
MISO and does not invoke the SDK cancel. Open/close, pins, power dependency,
clock, DSS and DMA word/FIFO configuration stay SDK-owned. After every open,
we redirect `SPIWFF3DMA_Object.hwi` (`HwiP_Struct`) using `HwiP_setFunc`.
Pixels never enter SDK lists or its SWI. The required non-NULL callback at
open is an unused no-op. `DMAWFF3_startTransaction(..., true)` retains the
SDK burst choice despite driverlib's HIF-only warning; see
[software-limitations #6](software-limitations.md#6-tx-only-lcd-dma-in-use-m1d-board-pending).

DMATX frees the source buffer; it does **not** mean wire completion. The HWI
clears TX interrupt/TXEN, releases the job constraint and gives the semaphore
from ISR with a yield. Task context stages/submits the next same-width chunk
without waiting, resetting FIFOs or toggling EN/HWCSN. The bounded idle poll
drains RX and requires TFE && !BUSY before DC edges/command DSS changes,
close/reopen for width/HZ/init, and after TX abort before cancel resets SPI1.
`idle_wait_max_us` retains the longest poll, including preemption and failure,
with wrap-safe TIME1U deltas. No board timing is claimed.

M1b deadlines, masked semaphore recheck, snapshots, latch and rearm remain.
Cancel ABORTs/INITs only TX with bounded polls, preserves JCTL, resets SPI1
FIFOs, clears flags/channel/NVIC pending state and balances its own sleep
constraint on every exit. Failed quiescence latches until board reset.
`CC35_LCD_DMA_SDK=1` retains M1c's pixel SPI_transfer/callback path, RX buffer
and SDK-specific cancel/detach. The default has no `st7789_rx` definition.

Build sequentially (literal 0/1, combinable with trace and radio-test flags):

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables 'CC35_LCD_DMA_SDK=1'
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables 'CC35_LCD_DMA_SDK=0 CC35_DMA_TRACE=1'
# Restore the default build after comparisons:
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1
```

`LCD DMA STATUS` starts `path=txonly|sdk`. TX-only adds jobs, completed,
unexpected, unexpected_bits, idle_wait_max_us and cancels. `completed` counts
TX-only completions; `sdk_completed` explicitly labels the old SDK count
(zero). Legacy failed/canceled/csn_deassert/other/short stay zero too. The SDK
line retains its old counter names after the path tag. Timeout snapshots
retain both DMA channels; TX-only RX rows carry `role=rx-unused` and raw
hardware values. Both builds turn LCD DMA priority on at the first SPI open;
`LCD DMA PRIO off|lcd|status` switches it at runtime.

Reviewer builds (Codex's sandbox could not link): `check.ps1` passes all host
and firmware-helper tests (16/16 helper tests). Default, `CC35_LCD_DMA_SDK=1` and
TX-only + `CC35_DMA_TRACE=1` build, sign and pass every audit with 0 warnings.
The default frees 16,352 B of DMEM; sizes are in [memory-map.md](memory-map.md).

Board results (wire rate, 10-minute UDP A/B, uploads, FR1 rerun) are in
[software-limitations.md](software-limitations.md) #5-#6 and
[flash-radio.md](flash-radio.md). LCD DMA priority is on from the first SPI
open (`LCD DMA PRIO off` undoes it at runtime).

### M1d reviewer board procedure

1. On the default image, run `LCD INIT`, `LCD TEST`, `LV RESUME`,
   `LV MODE dtcm8s`, `LCD SRC dtcm8`, `LCD RAW 100`, `LCD BENCH 100`.
   Repeat with `LV RESUME`, `LV MODE dtcm8c`, `LCD SRC dtcm8c`, RAW/BENCH;
   then `LV RESUME`, `LV MODE dmem16`, `LCD SRC dmem16`, RAW/BENCH.
   RAW/BENCH themselves report all three transports. LCD commands pause
   LVGL, so RESUME must precede MODE. Capture `LCD DMA STATUS`,
   `LCD TIMEOUTS`, `LCD DMA PRIO status`.
   Expect valid patterns/colors, `LCD OK ... actual_hz=40000000`, RAW
   `wire_pct` >=98.9% (23,040 us wire floor, about <=23,297 us/frame),
   `path=txonly`, jobs/completed advancing equally after waits, unexpected=0,
   unexpected_bits=00000000, cancels=0, all SDK counters=0 and timeouts
   count=0 recovered=0 latched=0. Idle maximum is measured, no threshold
   claimed. Initial priority enable=0.
2. Join with `WIFI JOIN WPA2 <ssid-utf8-hex> <password-utf8-hex>` (or the
   existing OPEN/WPA3 procedure); don't save credentials in logs. Require an
   IP from `WIFI STATUS`. Send `LCD DMA PRIO off`, `LV RESUME`,
   `LV SCENE full`. Capture baseline `WIFI STATS`, `LCD DMA STATUS`,
   `LCD TIMEOUTS`. On the load host, use the existing M1c reviewer's generator
   (not shipped in this repo; established seconds/KB-per-second arguments):

   ```text
   python <scratch>/udpblast.py <ip> 600 1000
   python tools/radioload.py <ip> --duration 600 --upload build/av.bin --ping --no-status --csv build/m1d-off-uploads.csv
   ```

   After UDP and again after uploads capture `WIFI STATS`, `LCD DMA STATUS`,
   `LCD TIMEOUTS`, `LV STATS`, `SYS STATS`. Require zero timeouts/cancels and
   unexpected events, advancing frames, valid display and successful uploads.
   Record rx_failed deltas, ping loss and upload_avg_kb_s. `--no-status`
   avoids the known upload-held HTTP status timeouts in this comparison.
3. Send `LCD DMA PRIO lcd`; require enable=1, first=actual TX, second=actual
   RX, maxblocks=8. Repeat both load commands/captures, saving uploads as
   `build/m1d-lcd-uploads.csv`. Then reviewer-build/flash `CC35_LCD_DMA_SDK=1`,
   select PRIO lcd and repeat (save `build/m1d-sdk-lcd-uploads.csv`). SDK
   expects `path=sdk`, completed increasing, failed=canceled=short=0 and
   timeouts=0. Compare rx_failed **deltas** and upload KB/s for all three
   runs; prefer zero new rx_failed, don't assume a throughput result. If
   clean, rerun FR1 rows 3-4 with `CC35_FLASH_RADIO_TEST=1`. Runtime flash
   saves stay boot-only pending that acceptance.

M1c adds opt-in `CC35_DMA_TRACE=1` (default 0, combinable with
`CC35_FLASH_RADIO_TEST=1`), a bounded Non-secure DWT/DebugMon abort tracer and
the independent `LCD DMA TRACE [clear]`, `LCD DMA STATUS`,
`LCD DMA PRIO off|lcd|status`, and `LCD TIMEOUTS FIRST` commands. Priority
stays at its boot value until explicitly changed; `off` restores that exact
value. First and last timeout contexts survive display reinitialization.
Default callback counters distinguish SDK failed/canceled completions from
M1b's local cancel. See [M1c mechanism, source inventory and reviewer steps](m1c-dma-abort.md)
for register sources, availability/self-test status, comparator allocation,
priority effects on HIF, probe fallback and interpretation limits.

M1c validation is **incomplete**: the full host check encountered existing
assetpack failures (including WinError 5 during pack publication), and the
firmware asset assembly cannot read `build/assets-short.bin` in this session.
No successful link/sign/audit, new final sizes or flashable tracer image are
claimed. The retained map/signed artifacts may still describe M1b. See
`docs/memory-map.md` for current validation evidence rather than the historical
successful M1b numbers below.

M1b adds a bounded LCD DMA completion watchdog and `LCD STATS` / `LCD TIMEOUTS`.
Both commands print lifetime `count`, `recovered`, `latched`, `consecutive`
counters plus the last pre-cancel SPI/DMA/job/HIF snapshot, even if the display
is unavailable or an upload is pending. No snapshot output occurs on failure
until requested. One recovered job is dropped; consecutive timeouts latch the
display off. `LCD INIT` rearms a quiesced display and `LV RESUME` returns it to
LVGL; a failed DMA abort/FIFO reset requires a reset. Console LV replies now
have bounds and diagnostic commands bypass display ownership. See
[M1b evidence and register inventory](m1b-dma-timeout.md) for SDK file:line
findings, exact timeout arithmetic, counters, success overhead, risks and the
reviewer's reproduction/expected output. The upload hang's cause remains unknown.

M1b validation (2026-11-20): `scripts/check.ps1` passes all 29 host tests and
9 firmware-helper tests (MSVC Win32, project warnings as errors). The final
default firmware builds/signs/audits with zero project or SDK warnings. Against
the freshly built FR1-checkpoint default, signed size is 1,707,692 -> 1,710,476 B
(+2,784); DTCM is 51,141 -> 51,621 B (+480), with 13,914 B free. DMEM remains
484,541 B used / 36,211 B free; CRAM remains 14,072 B; PSRAM reservations are
unchanged. The larger async metadata fits the existing LCD section alignment
padding. See `docs/memory-map.md` for the generated region/subsystem breakdown.
The final `-MakeVariables 'CC35_FLASH_RADIO_TEST=1'` build also signs and passes
all audits with zero project or SDK warnings: 1,715,920 signed bytes (+5,444
against M1b default), DTCM 51,757 B (+136; 13,778 free), DMEM 498,373 B
(+13,832; 22,379 free). That variant delta includes the opt-in FR1 experiment;
it is not an isolated M1b change against a checkpoint radio-test build. CRAM
and PSRAM remain unchanged. Final `build/fw` artifacts are the radio-test
variant; saved maps/JSON/logs use `build/m1b-default*` and `build/m1b-radio*`.
Hardware recovery, runtime stack margins and RAW/BENCH timing remain unmeasured.

FR1 adds an opt-in `CC35_FLASH_RADIO_TEST=1` background flash experiment and
`CC35_WIFI_BOUNCE_CPU=0` stock-HIF control. The default P2 boot-only policy stays
in force. See [flash-radio.md](flash-radio.md) for commands, field definitions,
build blockers and the reviewer matrix; no coexistence verdict is claimed.

M1 adds independent `SYS RESET|CPU|MEM|STATS`, low-priority `SYS LOG <ms>|off`,
optional `LV MEM 0|1`, and a diagnostic transport timeline. See
[hardware-profile.md](hardware-profile.md) for definitions, validation limits,
scenario runner, budgets and exact reviewer steps. Normal SYS statistics do
not reset or change the existing LV/ASSET report fields. `LV_PROF=1 LV_TRACE=1`
selects the timeline instead of the drawing accumulator; normal profiling
remains `LV_PROF=1`. M1's firmware link/sign/audit and host simulator suite are
currently blocked as documented there; no new board result is claimed.

P2 adds a single persistent pack slot; its [layout and exact reviewer procedure](assets.md#p2-flash-persistence)
supersede historical A2/A3 slot sizes and `src=flash` labels below. Both Wi-Fi
and offline builds now embed `build/assets-short.bin` (62,358 B). The signed
application budget is **1,806,336 B**, with an audited **64 KiB minimum margin**.
OTA stays off. Toolbox 4.3.23's generated linker FLASH_SIZE ignores vendor
storage, so `cc35xx_freertos.cmd` explicitly limits the real slot to `0x1bb000`
including its reserved 8 KiB prefix; the audit compares the physical layout.

| P2 command | Result |
|---|---|
| `ASSET SAVE` | Revalidate retained PSRAM pack, refuse if >1,310,656 B, stage high-DRAM NOINIT request, reset after 2 s, save/verify before Wi-Fi starts |
| `ASSET ERASE` | Same reset handoff; erase/verify first store sector, invalidating the persistent pack |
| `ASSET FORGET` | Clear P1 retained PSRAM header and select builtin; RESET can still load the store |
| `ASSET LIST` | Active `src=psram\|store\|builtin` and `store_capacity=1310656` |
| `ASSET SRC flash` / `ASSET SRC builtin` | Select immutable builtin fallback; RESET reapplies boot priority |
| `POST /save` (bodyless) | 202 `{"ok":true,"reset":true}` after validation/staging, or 409 with reason; same early-boot save |
| `GET /status` | `pack.source` uses the same three names; `pack.store_capacity` reports persistent capacity |

The source order is retained PSRAM, then flash store loaded into the existing
PSRAM buffer, then builtin. SAVE/ERASE never touch flash while the radio runs.
All XMEM handles and the runtime write window close before LVGL/Wi-Fi startup.
No extra pack-sized buffer is allocated. ERASE does not discard a separately
retained upload: FORGET it when testing builtin fallback. Upload failure drops
the working copy; RESET reloads an untouched persistent store.

Run both firmware configurations (host encoder required first):

```powershell
powershell -ExecutionPolicy Bypass -File scripts/check.ps1 -Clean
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -Clean
powershell -ExecutionPolicy Bypass -File scripts/memmap.ps1 -Variant p2-wifi1 -Document
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -Clean -MakeVariables CC35_WIFI=0
powershell -ExecutionPolicy Bypass -File scripts/memmap.ps1 -Variant p2-wifi0
```

The P2 audit also checks the exact vendor/NVS/key/app offsets, protected-storage
programming flags, NOINIT request at `0x2807ffe0` and exclusion from boot copy
tables, and SDK flash critical routines in CRAM. The first P2 layout changes
NVS/key/app locations; same-layout reflashes are configured to preserve the
store, whereas reverting to the previous layout can overwrite it. Board tests
and erase/program durations remain pending; no hardware was used to implement P2.

A5 adds I2SWFF3 output and audio-master video playback in both Wi-Fi and offline
builds. See [audio.md](audio.md) for commands, format, memory and board procedure.
The historical descriptions below predate audio; the optional EC11 push is now
disabled because GPIO17/BP.4 belongs to I2S SD1.

The default A3 image now links station Wi-Fi and an HTTP pack uploader;
see [wifi.md](wifi.md) for its memory/flash budgets, endpoints and reviewer
procedure. `CC35_WIFI=0` builds the offline A2 variant described below.

For the A2 asset additions, memory reservations, protocol and reviewer procedure,
see [A2 asset playback](#a2-asset-playback). Earlier F1/F2 figures below are
historical baselines.

This application boots the shared LVGL 9.6 fan UI and contains a UART line
console, ST7789 driver, LVGL comparison bench and F1 transport benchmark.
In the historical/offline variant no game, application Wi-Fi/network, audio,
WAD, standalone state, raw/tune diagnostic or memory-controller uDMA path is
linked. The proven TI boot packaging still includes TI's separate WSOC image;
that is distinct from linking a Wi-Fi driver into the application map.

## Build, sign and inspect

From this worktree's root in Windows PowerShell:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -Clean
powershell -ExecutionPolicy Bypass -File scripts/test-fw-host.ps1
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -DryRun
```

The fixed configuration is board #2X, PSRAM=1, IS25WJ032F, OTA disabled.
Tool locations are in `firmware/cc35xx/paths.mk`. Environment
variables or `-MakeVariables NAME=value` override tool paths. The board
configuration is intentionally fixed. A3's `configure-wifi.ps1` generates a
worktree-local SysConfig input with the optional SDK kernel/crypto settings;
the board pin/memory/signing template stays shared.

### Console baud

Product, demo and lite firmware default to **4,000,000 baud, 8N1, no flow control**.
The boot banner reports the build's `UART1` rate. To build for an older terminal or adapter, pass
`-MakeVariables CC35_CONSOLE_BAUD=115200` to `scripts/build-fw.ps1`.

In SDK 10.20, `UART2WFF3.c` passes half the 160 MHz CPU clock to
`UARTConfigSetExpClk`. The UART divider is `80 MHz / (16 × baud)`, rounded to
1/64 (CC35xx TRM §17.3.2). At 4 Mbaud it is exactly `1 + 16/64`, yielding
4,000,000 baud and 0% divider error. At 3 Mbaud it rounds to `1 + 43/64`,
yielding 2,990,654 baud (−0.312%). The doom_cc35 M1.3 measurements recorded
zero board-to-PC errors at 4 Mbaud and a PC-to-board ceiling near 131 KB/s
over the XDS110.

PC tools share the 4 Mbaud default. Set `$env:CC35_BAUD = '115200'` to target
a legacy image, or pass `--baud 115200` where supported. `packload.py` uses
`--console-baud` for the base rate and keeps `--baud` for the requested upload
rate. The panel accepts a numeric `baud` in its settings. `console.py`,
`benchrun.py` and the panel probe with `MEM`, retry once at 115200 if needed,
and report the responding rate.

Firmware builds are incremental and compile in parallel. Use `-Jobs N` or
`MAKE_JOBS` to set the compiler job count and `-Clean` to start over. See
[build notes](build-here.md#incremental-firmware-builds) for rebuild triggers.

The build wrapper validates that `build/` and `build/fw/` are regular directories
inside this worktree before cleaning, and confines TEMP/TMP to `build/fw/temp`.
`stage-toolbox.ps1` copies Toolbox into `build/fw/toolbox-runtime` so its
installation-relative logs/cache stay here. SDK and reference trees are read-only.
The copied TI makefile's explicit `tool_settings.json` target avoids device
auto-detection. Signing follows the reference exactly: `sdk_example_key`,
`classic_rot`, and the staged Toolbox
`flash-images-builder/signing_module/sign.py`. No private key is copied into
source. Fuse updates, factory reset and protected-storage programming are off.

The wrapper fails on project compiler warnings, missing artifacts or a failed
`tools/fw_audit.py`. It leaves:

| Path under `build/fw/` | Purpose |
|---|---|
| `spi_screen.out` | Target ELF with debug symbols |
| `spi_screen.map` | Region and input-section placement |
| `memory.json` | Size/configuration/placement audit evidence |
| `build.log` | Compiler/linker/signing output |
| `syscfg/` | Generated pin, DMA, RTOS and boot settings |
| `toolbox/primary_vendor_image.sign.bin` | Signed application image |
| `toolbox/tool_settings.json` | Programmer manifest with absolute artifact paths |

Rebuild after moving the worktree. Run `scripts/check.ps1 -Clean` for the
simulator and firmware host tests; the standalone firmware script remains available.
It uses Win32 MSVC `/W4 /WX`, explicit installed Windows SDK/toolset discovery
and the reference's disabled tracker settings for restricted sessions.

`EXTRA_SOURCE_DIRS` lists additional directories containing C files;
`EXTRA_INCLUDE_PATHS` lists includes (use absolute forward-slash paths when
invoking make directly). Both default to empty. All target files receive
`SPI_TARGET_CC35=1` and `LV_CONF_PATH` pointing to this repository's
`config/lv_conf.h`. Every LVGL `src/**/*.c` is compiled with unique object names
and separate warning flags (`-w`). Project sources keep `-Wall`; the wrapper
rejects project warnings including UI/config. Disabled features compile out;
the linker removes unused sections. A linker command file avoids Windows' command
length limit. Vendored LVGL is unchanged.

`LVPORT_DEFAULT_MODE=dtcm8s|dtcm8c|dmem16` selects the boot transport.
`LVGL_FAST_MEM=0|1` defaults to **1** (board-measured, see
`docs/benchmarks.md`): fast-code annotations map to `.TI.ramfunc`,
BINIT-copied into CRAM. CRAM overflow fails the link. Cost: CRAM use
2,208 -> 14,280 B of 32,768 B. `LVGL_OPT` (default `-Oz`) sets LVGL's own
optimisation level; `-O2` measured no gain. Pass overrides through
`scripts/build-fw.ps1 -MakeVariables NAME=value`.

The audit checks the signed image against SysConfig's physical app slot:
`vendor_app_slot1_size * 1024` = **3,117,056 bytes**, failing on overflow.
The generated linker FLASH_SIZE includes an additional 8 KiB reserved prefix;
that prefix is not application payload space.

## F2b drawing profiler and demo

Normal builds use **LV_PROF=0**: LVGL's hooks compile out and the accumulator
is not linked into the firmware. Enable it explicitly for diagnosis:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -Clean -MakeVariables LV_PROF=1
powershell -ExecutionPolicy Bypass -File scripts/check.ps1 -Profile
build/host/Debug/spi_sim.exe --prof 4000 --scene fan --format rgb565s --demo sweep
build/host/Debug/spi_sim.exe --prof 4000 --scene fan --format rgb565s --demo realistic
```

The CMake option is `-DLV_PROF=ON`; `check.ps1` explicitly selects OFF unless
`-Profile` is supplied. `--prof` and `LV PROF` report an explicit disabled error
in normal builds. Profiling does no output or allocation in frame paths.
The common accumulator uses 96 pointer-keyed static tags and a 32-scope stack,
64-bit totals and unsigned 32-bit clock differences. It reports overflow and
unbalanced scopes; discard captures with either nonzero. Begin/end pairing is
LIFO because separate LVGL string literals need not have identical addresses.
Hooks are `LV_PROFILER_BEGIN/END` and `BEGIN_TAG/END_TAG` via
`LV_PROFILER_INCLUDE`; DRAW and REFR are enabled, other categories off. Label
hooks are part of DRAW in 9.6. The built-in trace recorder is disabled.

The target timer is F1's `prof_cycles`, subtracting accumulated flush/wait
callback cycles so SPI blocking does not masquerade as drawing. The target's
state lives in DMEM. The Windows renderer has a separate worker even with one
draw unit: the simulator supplies two independent states through a context
callback, measures both with QueryPerformanceCounter and merges only after
refresh completion. No OS dependencies enter `common/` or `ui/`.

The top 15 rows are sorted by inclusive cycles, converted to microseconds per
frame, calls per frame, self microseconds per frame and self time as a percentage
of measured render time. Inclusive nested rows overlap. Host main/worker times
also overlap, and worker wait/preemption is wall time, so percentages across
owners are not additive CPU utilization. The capture includes refresh setup
and draw hooks during scene updates; target render-event timing is narrower.
Use draw tags and call counts for ranking, and uninstrumented `LV BENCH` for
performance. `LV PROF` uses a fresh relative scene origin, a 256 ms warm-up,
hides the overlay during capture, then restores it. No output occurs until
capture ends. Memory/overhead/results are in `docs/benchmarks.md`.

`sweep` retains the original eight-second triangle and is the simulator/test default.
`live` (FS1) is the firmware's boot profile: the fan screen shows the measured RPM
instead of a script (see the fan section in [hardware](hardware.md)). It is not a
benchmark profile; `LV BENCH` restores it afterwards.
`realistic` samples that triangle's values once per second, with speeds
0/25/50/75/100/75/50/25%. Icon angle analytically integrates those held speeds,
so it continues moving between value updates without depending on call cadence.
At 0% it stops. Headless `--dump`, `--bench` and `--prof` accept
`--demo sweep|realistic|live|off`; `LV DEMO` selects the board's profile. Fan
`LV BENCH` always measures both profiles and restores the selection afterwards.

F2b keeps an opaque central content object to avoid redrawing the underlying
arc for text-only invalidations. The icon uses 120 A8 frames at the same integer
angles as before. Regenerate `ui/ui_fan_atlas.c` from the worktree root with
`build/host/Debug/spi_icon_atlas.exe`; its reference renderer is
`ui/ui_fan_blades.c`. The atlas is generated with LVGL's rounded-line renderer,
using white on black and six-bit green as alpha (small edge quantization).
Transparent pixels preserve the ring behind the icon. The CPU reads this
constant atlas from flash; SPI DMA still reads the original DTCM/DMEM bands.

## LVGL port

One priority-1 FreeRTOS task owns every LVGL call with `LV_OS_NONE`. The
console owns UART output, posting commands through a static one-element
request queue and waiting on a separate reply queue before printing the
response. Neither console nor SPI ISR calls LVGL. Fan bench measures sweep
then realistic in all three modes (about 6*N + 1.6 seconds); full bench still
takes about 3*N + 0.8 seconds. Results are staged in a 4096-byte DMEM response.

`lcd_buffers.c` owns F1's original arrays: a **32,640-byte DTCM pair** and a
**32,640-byte DMEM pair**, each buffer 240x34 pixels / 16,320 bytes. Both LVGL
and the LCD bench claim these same arrays exclusively. There is no duplicate
DTCM reservation. Any `LCD *` command synchronously pauses/drains LVGL and
releases its claim. It leaves LVGL paused until `LV RESUME` reclaims the
buffers, reinstalls format and buffers, and invalidates the complete screen.

| Mode | Buffers | Renderer format | Pixel transfer |
|---|---|---|---|
| dtcm8s (boot default) | DTCM, 160 MHz | RGB565_SWAPPED | direct 8-bit DMA, wire order |
| dtcm8c | DTCM, 160 MHz | RGB565 | REV16 swap in place, direct 8-bit DMA |
| dmem16 | DMEM, 80 MHz | RGB565 | direct 16-bit DMA, native order |

Mode switches drain DMA before changing buffers/format, then invalidate the
screen. LVGL renders band B while A transfers, waits before submitting B,
and reuses A. `flush_cb` sets the rectangle window and submits one async job.
Dirty rectangles have packed width*2 stride (`LV_DRAW_BUF_STRIDE_ALIGN=1`);
narrow rectangles may be taller than 34 rows but stay within 8,160 pixels.
Full-screen redraw is eight bands and 115,200 bytes.

In LVGL 9.6 `lv_refr.c:wait_for_flushing`, returning from `flush_wait_cb`
causes LVGL to clear its flushing flag. The callback **does not call
flush_ready**. The final DMA is also drained after refresh; outside LVGL's
wait machinery the port explicitly calls flush_ready before handoff. On
transport error, count it, discard remaining frame transfers, reinitialize
with the saved panel configuration, and invalidate for retry. Failed panel
reinitialization is retried on later frames.

`lv_tick_set_cb` uses the monotonic FreeRTOS 1 kHz tick. Timing uses F1's
calibrated DWT or SysTick cycle source, accumulating short intervals in 64 bits
before the cycle counter's 26.84-second wrap. Power policy stays disabled for
this POC so profiling covers DMA waits and idle consistently.

The unchanged shared `ui_bench_create/step` calls `ui_fan_create/ui_demo_step`
for fan and builds moving bars for full. Light frames are paced to 16 ms;
wire-bound frames yield without an additional 16 ms sleep. Bench recreates
the scene with a fresh relative demo origin for each mode, warms up for at
least 256 ms, and measures N seconds. Overlay is hidden/paused during bench
and restored afterward. For the full comparison send `LV SCENE full` then
`LV BENCH`; fan bench prints that reminder.

`LV STATS` reports/reset the window since the previous stats query, mode,
scene, demo, perf or resume change, or bench/profile reset. Render cycles bracket LVGL's
RENDER_START/READY events minus **all** flush/wait callbacks, including swap.
Wait includes the final DMA drain; swap only times the in-place conversion.
Frames count actual render events. Bands/bytes count attempted rectangle
payloads; errors are per window. No formatting/output occurs per frame.

`task_busy_pct` is **LVGL active interval share**, scene update + timer/render/submit
minus DMA waits, divided by wall time. ISR/preemption costs inside those
brackets may be included. `idle_pct` independently measures the whole system's
FreeRTOS idle-task share: a SysConfig idle hook identifies the idle task and
`traceTASK_SWITCHED_IN` accounts its scheduled intervals in scheduler ticks.
Other priority-zero tasks are not mistaken for idle. This has 1 ms granularity;
ISR time while idle is scheduled is charged to idle, as with conventional RTOS
task runtime statistics. Power policy remains disabled. Sysmon now uses this
idle-task callback too. Its stock millisecond-based FPS/render values can differ
from cycle-based console measurements.

Target config retains S1's 64 KiB TLSF pool, fonts 14/20/48, software RGB565
and swapped drawing, sysmon/observer and 16 ms refresh. Logging is off;
allocation/null assertions halt on POC failures, expensive object/style/heap
asserts are off. `LV_ATTRIBUTE_LARGE_RAM_ARRAY` places the built-in pool in
DMEM. `lv_mem_monitor` supplies used/free and lifetime allocation high-water.
No target dependency enters `ui/`.

The LVGL stack is a provisional **12,288-byte static DMEM allocation**,
leaving DTCM and the RTOS heap available. FreeRTOS fills stacks with 0xA5
(overflow-check mode 2); `vTaskGetInfo(..., pdTRUE, ...)` scans that pattern.
`stack_free_min` is minimum **free bytes**; peak used = 12,288 minus that
number. `MEM` reports the console's 4,096-byte stack watermark. Board stack
measurements must precede shrinking either reservation.

## LVGL console

Commands are case-insensitive and reject extra/invalid arguments.

| Command | Result |
|---|---|
| `LV STATS` | Snapshot/reset window: FPS, frames, bands/bytes per frame, render/wait/swap us per frame, task busy %, pool used/free/high-water, stack minimum free, errors |
| `LV MODE dtcm8s\|dtcm8c\|dmem16` | Drain/switch buffers and format; invalidate; reset stats |
| `LV SCENE fan\|full\|assets\|app` | Recreate shared scene; reset stats. `CC35_LVGL_DEMOS=1` adds `widgets\|benchmark\|music\|stress` (see DEMO1 below); `fan` returns to the live fan screen |
| `LV PERF 0\|1` | Hide/pause or show/resume sysmon; reset stats |
| `LV DEMO off\|sweep\|realistic\|live` | Hold current setpoints, select a deterministic demo profile, or `live` (measured RPM, knob sets the PWM; the boot default); recreate scene/reset stats |
| `LV PROF [seconds]` | Default 5, range 1..60; warm up/reset/capture current scene/profile and print top 15 tags; requires `LV_PROF=1` |
| `LV PAUSE` | Drain and release LCD/buffers |
| `LV RESUME` | Reclaim LCD/buffers; redraw in selected mode |
| `LV BENCH [seconds]` | Default 5, range 1..60; fan: six STATS rows, sweep then realistic, each dtcm8s/dtcm8c/dmem16; full: three rows; restores mode/demo/perf |

`LV MODE`/`LV BENCH` while paused print ERROR; scene/perf changes are allowed.
`LV OK` acknowledges configuration commands. Boot prints `SPI SCREEN F2`,
`TIMEBASE source=... hz=...`, `LCD INIT OK`, and
`LVGL 9.6.0 mode=dtcm8s pool=65536 stack=12288 DMEM band_rows=34 buffers=2`.
The animated fan appears immediately.

## DEMO1 LVGL demos on the board (`CC35_LVGL_DEMOS`)

Four animated demos run on the panel with no input, for the 2026-11-29 demo. They are
trimmed, 240x240 re-implementations of the LVGL 9.6 demos in `ui/lvdemos/` (MIT, copyright
lines kept in each file and in `ui/lvdemos/LICENCE.txt`); `third_party/` is untouched.
They use only `lvgl.h`, so the simulator renders the same code.

| Variable | Default | Effect |
|---|---|---|
| `CC35_LVGL_DEMOS=1` | 0 | Builds `ui/lvdemos/*.c`, enables flex/bar/button/tabview in `config/lv_conf.h` (only under `SPI_TARGET_CC35 && CC35_LVGL_DEMOS`, or on the host), adds the console commands below and `lvgl_demos=widgets,benchmark,music,stress` to `BENCH INFO` (`lvgl_demos=0` when off). Never in the lite image (forced to 0). |
| `CC35_DEMO=1` | 0 | **Demo preset**: `CC35_SIV_OTA=1` + `CC35_LVGL_DEMOS=1` (each still overridable on the command line); every other default is kept (`CC35_MEDIA_PRIO=2`, `CC35_LZ4_FAST=2`, xflash, trace, audio, video). |
| `CC35_FLASH_MB=16` | 4 | O1c: the 16 MB W25Q12PW build with a Toolbox OTA map and the Wi-Fi install path in the full product (`CC35_SIV_OTA=1` is forced, `VERSION=0.m.r.b` selects the vendor version, builds into `build/mb16/<VERSION>`; `CC35_DEMO=1` gives the demo preset on it). The audit keeps the 64 KiB headroom floor for every 16 MB image, demos included. Flash and update files: `scripts/build-16mb-demo.ps1`, `scripts/flash-16mb.ps1`. Details in [siv-ota.md](siv-ota.md#16-mb-product-install-o1c). |
| `CC35_SYS_TASKLOG=1` | 1 on 16 MB, 0 elsewhere | Compiles in the per-task stream for `SYS LOG <ms> tasks` and the stack-scan comparison mode `tasks=scan`. `BENCH INFO` reports the compiled flag as `tasklog=`. The task stream is off until requested. See [SYS TASKS](#sys-tasks-cc35_sys_tasklog1). |

Build the demo image with one command (signed, ready for `scripts/flash.ps1`):

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables "CC35_DEMO=1"
```

The audit waives the 64 KiB slot headroom floor for an image that links the demos
(`tools/fw_audit.py`); it still fails if the signed image does not fit the slot.

| Console | Result |
|---|---|
| `LV SCENE widgets\|benchmark\|music\|stress` | Delete the current scene's objects and start the demo (only the built ones parse; the help line lists them) |
| `LV SCENE fan` | Free the demo (its timers, animations and display listener go with its root object) and return to the live fan screen |
| `LV DEMO RESULT` | Benchmark demo only: `LV DEMO RESULT loops=N scene=<current> fps rectangle=.. rectangles=.. labels=.. arcs=.. scroll=..` (`pending` for scenes not yet measured). Printed on request only |
| `LV STATS` | `scene=` is the demo name; `pool_high` is the LVGL pool high-water |
| `ASSET PLAY <id> [loops] [noaudio]` | Plays a video whose pack has an `<id>_audio` entry without audio (the "video + update" highlight) |

What each demo does (all keep moving without touch):

| Demo | What the panel shows | Trimmed against upstream |
|---|---|---|
| `widgets` | Tabview (Profile, Analytics, Shop) whose slideshow scrolls each tab down and back, then slides to the next tab, forever | Own cards instead of upstream's images, charts, tables, switches and sliders; fonts 14 and 20 only |
| `benchmark` | Five scenes of 3.5 s each, looping: single rectangle, nine rectangles, ten labels, four arcs, scrolling containers; all colour/angle/scroll animated | Upstream's long render-scene list cut to five; no image/shadow/alpha scenes; FPS summary only on `LV DEMO RESULT` |
| `music` | Radial 32-bar spectrum driven by the upstream `spectrum_1` table, rotating, with a note icon | No track list, album art, playlist or buttons; auto-plays from the first sample. Bars are scanned straight into the render band (AV2, [benchmark-experiments](benchmark-experiments.md#av2-av-loop-gaps-and-the-music-scene)) instead of `lv_draw_triangle`: 18.6 fps before on the board |
| `stress` | A 3x3 grid of coloured cards that keeps adding and deleting bars and buttons with looping animations (object create/delete churn) | Capped at nine live cards; fixed palette |

No new fonts: the demos use Montserrat 14/20 (already in the product) and the built-in
symbols. LVGL pool high-water in the simulator at 240x240 (`spi_sim --bench 4000 --scene X`):
widgets 14,236 B, benchmark 8,040 B, music 11,116 B, stress 10,872 B. The existing 64 KiB
pool in DMEM is enough (the largest is 22% of it), so `LV_MEM_SIZE`, the pool placement and
the DMEM layout are unchanged and the DMEM audit result is unchanged (DRAM 495,805 B used,
same as the SIV image). `check.ps1` fails a demo above 32 KiB of pool.

### Flash size table (unsigned main FLASH from the linker map; signed = unsigned + 6,700 B)

| Build | Main FLASH | Signed | Slot headroom (1,806,336 B) |
|---|---:|---:|---:|
| Default product (this change) | 1,733,812 | 1,740,512 | 65,824 (floor 65,536; HEAD was 65,984, +160 B for `noaudio` parsing and the help/BENCH INFO text) |
| `CC35_SIV_OTA=1` | 1,741,992 | 1,748,692 | 57,644 |
| **Demo preset `CC35_DEMO=1`** | 1,756,264 | **1,762,952** (measured) | **43,384** (floor waived for this image) |
| Demo preset + `CC35_XFLASH=0` | 1,738,532 | 1,745,232 | 61,104 |
| Demo preset + `CC35_BENCH_TRACE=0` | 1,755,432 | 1,762,132 | 44,204 |
| Lite B (`CC35_OTA_LITE=1 CC35_SIV_OTA=1 OTA_LITE_VARIANT=B`) | n/a | 1,331,804 (unchanged) | n/a |

The preset fits without turning anything off: 1,806,336 - 1,762,952 = 43,384 B spare. Cost of
the demos over the SIV image: **+14,272 B** flash (linker FLASH used; module-summary diff below):

| Part | Flash B | Notes |
|---|---:|---|
| `lv_demo_widgets` | 1,296 | |
| `lv_demo_benchmark` | 1,646 | +56 B RW |
| `lv_demo_music` | 2,531 | 1,813 B is the spectrum table |
| `lv_demo_stress` | 504 | |
| `ui_lvdemos` | 427 | scene registry, helpers |
| LVGL flex layout | 3,108 | stress grid |
| LVGL bar | 2,039 | widgets, stress |
| LVGL tabview | 1,277 | widgets |
| LVGL button, core, misc, console glue | ~1,500 | |

Switches that give room back, if a later image needs it: `CC35_XFLASH=0` -17,732 B (loses
the external-flash video store, `ASSET SRC xflash`, `XF ...`; pointless once the 16 MB part is
the main flash), `CC35_BENCH_TRACE=0` -832 B (loses `SYS TRACE`). They are not part of the preset.

### DEMO1 board procedure (reviewer; not run by the implementation agent)

1. `scripts/build-fw.ps1 -MakeVariables "CC35_DEMO=1"`, flash as usual, `FAN 100` before looking.
2. `BENCH INFO`: expect `lvgl_demos=widgets,benchmark,music,stress`. `HELP` lists the four scenes.
3. `LV SCENE widgets`: tab bar on top; Profile card scrolls down and back, then the tabs slide
   Profile -> Analytics (bar chart, target bar) -> Shop (three product cards) -> Profile.
4. `LV SCENE benchmark`: colour-cycling square, 3x3 rounded squares, ten "Hello LVGL!" labels
   in changing colours, four rotating arcs, a scrolling list; title in the top-left names the
   scene; repeats every 17.5 s. After a minute `LV DEMO RESULT` prints loops>=1 and an fps per scene.
5. `LV SCENE music`: purple/pink radial bars around a note icon, rotating and pulsing.
6. `LV SCENE stress`: 3x3 grid that keeps filling and replacing cards, bars and check-mark buttons pulsing.
7. After each, `LV STATS` (scene name, `pool_high` below ~15,000, errors=0), then `LV SCENE fan`:
   the live fan screen returns; knob still drives the PWM.
8. Video + update highlight: `ASSET PLAY <id> 5 noaudio` on a pack with an `_audio` entry plays
   the video with no audio.

## A2 asset playback

A2 adds `assets/*.c`, `ui/ui_assets.c`, and `platform/cc35xx/asset_player.c` to
the existing build without changing the fan UI, vendored LVGL or transport
driver. The application still has no network stack or flash writer. F2's
queued pause/drain/release handoff serializes VIDEO playback and pack replacement
against the single LVGL owner. The console calls no LVGL APIs; the LVGL task
creates/recreates the shared asset screen and runs its decoded-frame provider.

Build the host encoder first, then firmware:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/check.ps1 -Clean
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -Clean
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -DryRun
```

When `build/assets-test.bin` is absent, build-fw generates the standard four-entry
test pack with the locally built `build/host/{Release,Debug}/assetpack.exe` and
local ffmpeg. It fails clearly when the encoder or ffmpeg is missing. An
explicit pack is selected with `-MakeVariables ASSET_PACK=build/custom.bin`;
paths are relative to the repository root or absolute. Direct make also
accepts ASSET_PACK but does not generate a missing default pack.
`tools/embed_assets.py` generates `build/fw/asset_blob.s`, a TI clang `.incbin`
stub. This keeps large generated byte arrays out of C source. Link overflow or
the physical signed app-slot audit fails the build when a pack does not fit.

| Storage | Placement / size | Ownership |
|---|---|---|
| `.asset_flash` | XIP flash, 32-byte aligned; default pack 1,464,598 B plus section padding | Immutable, CPU reads only |
| `.psram_boot_scratch` | `0x60000000`, 4096 B, NOLOAD | Never used by the app; reference ROM/boot chain rewrites page zero |
| `.asset_psram` | `0x60001000` through `0x607fffff`, **8,384,512 B**, NOLOAD | One replaceable pack; CPU read/write only |
| VIDEO draw bands | Existing `.dtcm_dma`, two x 16,320 B | Exclusive F2 handoff, direct 8-bit host DMA |
| ANIM and IMAGE pixels | `.internalRAM.bss.assets`, two x 43,200 B | Retained DMEM images, outside LVGL heap |
| Upload parser / input | `.internalRAM.bss.assets`, 4,112 + 512 B | CPU only |
| UART bulk read scratch | `.internalRAM.bss`, 512 B | Internal SRAM, copied before returning to callers |
| UART RX ring | Generated internal SRAM, 8192 B (was 256 B) | SDK UART2 DMA |

The PSRAM sections use explicit addresses because TI's linker may reorder
region-assigned sections by size. A2's audit checks the exact pack base and
capacity, flash alignment/bounds, DMEM asset inputs, unchanged DMA bands and
signed slot headroom. PSRAM linker free is zero because the complete usable
region is reserved; unused space *inside* the pack region is capacity minus
validated pack bytes (6,919,914 B with the standard pack). No extra PSRAM heap,
frame buffer or startup zero-fill image is created. Validity lives in internal
zero-initialized state; contents are invalid after reset regardless of retention.

Final clean A2 build (2026-11-17, LV_PROF=0), from `build/fw/memory.json`:

| Item | A2 bytes | Change from F2b normal baseline |
|---|---:|---:|
| Signed application | **1,922,504** | +1,478,432 (includes pack) |
| Physical app slot headroom | **1,194,552** of 3,117,056 | — |
| DTCM used / free | 54,100 / **11,435** | used +272 |
| DMEM used / free | 254,368 / **266,416** | used +99,472 |
| CRAM used / free | 14,072 / 18,696 | used +224 |
| PSRAM reserved / linker free | 8,388,608 / 0 | used +8,388,608 |
| Standard pack / free within pack region | 1,464,598 / **6,919,914** | — |

DMEM growth is 91,024 B of asset buffers/parser/input, 512 B UART bulk scratch,
and 7,936 B additional generated UART ring storage. DMA pairs, LVGL pool,
task stacks and RTOS heap reservations remain at their F2b sizes. Runtime heap,
pool and stack watermarks still need board measurement. Clean host checks pass
12 main CTests plus 4 firmware helper CTests; final firmware builds/signs/audits
with **0 project and 0 SDK/generated warnings**. `flash.ps1 -DryRun` passes.
No hardware, network, secret files or git writes were used.

Console additions:

| Command | Effect |
|---|---|
| `ASSET FORGET` (P1) | Clear the retained PSRAM header, drop PSRAM validity, fall back to the flash pack; the next boot prints `ASSET RESTORE none` |
| `RESET` (P1) | Soft reset (`Power_reset()`, i.e. RSTCTL.SOCAON) after printing `RESET soft reset via Power_reset`, a 20 ms UART drain and a D-cache flush. Accepted even during an HTTP upload. The PSRAM pack survives; see "P1 retained pack" in [assets.md](assets.md) |
| `ASSET LIST` | Source/validity/capacity and manifest, type/format/version, packed/raw bytes and codec counts; P1 adds `restored=0\|1 seq=<n>` right after `src=` |
| `ASSET COPY` | Invalidate PSRAM, CPU-copy embedded pack, report copy us/MB/s, validate pack before exposing it |
| `ASSET SRC flash\|psram` | Select validated source; PSRAM selection fails when invalid |
| `ASSET PLAY <id> [loops=1] [noaudio]` | VIDEO only, loops 1..1000; with `noaudio` an `_audio` partner is not started (video-only loop, same frame timing); synchronous end statistics; restores prior pause state |
| `ASSET ANIM <id>` | Choose an ANIM/IMAGE with decoded size <=43,200 B; recreate asset scene if active |
| `LV SCENE assets` | Shared dark-background screen, centered ANIM, corner IMAGE, ID/FPS label |
| `LV BENCH [seconds]` / `LV STATS` | Existing render/FPS/transport/memory records plus `ASSET LV src=...` |
| `ASSET LOAD <bytes> <crc32hex> [baud=1000000]` | Binary host loader; use packload.py, not a terminal paste |

P1 boot line: after `TIMEBASE` and before `LCD INIT`, the retained PSRAM pack is
re-validated and one of `ASSET RESTORED bytes=<n> crc=<hex> seq=<n> ms=<t>` or
`ASSET RESTORE none|invalid reason=<why> ms=<t>` is printed. `GET /status`
reports `"restored":true|false,"seq":<n>` in its `pack` object.

`ASSET PLAY` reports frames, rational target/achieved FPS, late frames, average
and max decode us, SPI wait us/frame, decoded/sent/compressed bytes per frame,
elapsed us, source and errors. Its scheduler decodes the next free DTCM band
before waiting for the pending band, sends only non-SKIP rectangles in wire
order, and drains on every exit. Absolute rational deadlines include the last
frame's hold and never drop VIDEO dependency frames. All output happens after
playback. ANIM decoding runs from a timer in the LVGL task, following its prior
refresh/final DMA drain; only the image area is invalidated. Asset bench uses
the same scene across dtcm8s, dtcm8c and dmem16. Scene errors fall back to fan
with an explicit error when selected through `LV SCENE assets`.

### A2 upload wire protocol

The protocol adapts the reference loader's sequenced CRC chunks, duplicate
protection, bounded retries, baud ACK-before-close and automatic fallback. It
uses ASCII replies instead of the reference project's binary telemetry and
stop-and-wait instead of go-back-N, keeping the new target console independent.
There is no authentication or persistent flash write; CRC protects transport.

1. Host opens at the configured console rate and sends `ASSET LOAD size crc baud\n`.
   The board replies `ASSET BAUD <effective-rate>` at the console rate. The
   effective rate is the higher of the console rate and requested rate (115200..4,000,000).
2. If the effective rate is higher, both ends switch to it. The board waits
   150 ms before sending `ASSET READY` at the effective rate.
3. Each host packet is `41 50 | sequence:u32le | length:u16le | payload | CRC32(payload):u32le`.
   Length is 1..4096; sequence begins at zero. Packet size is length+12 bytes.
   The receiver scans for AP, rejects bad lengths/CRCs, and only writes the
   next expected sequence whose payload fits the remaining transfer.
4. Reply `ASSET ACK sequence status`: 0 accepted, 1 bad CRC/length, 2 wrong
   sequence. Status 2 names the next expected sequence, cumulatively confirming
   a previously accepted duplicate. Wrong/duplicate packets never rewrite bytes
   or advance progress. Host retries at most 12 times per chunk.
5. After all bytes, board checks the ordinary CRC32 sent in LOAD, then
   `asset_pack_open` verifies the pack's own CRC (its CRC field treated as zero),
   entries, bounds and block metadata. It publishes PSRAM only after success.
   `ASSET DONE <asset_error> bytes=... crc=... elapsed_us=... KB/s=... naks=... psram_valid=...`
   reports transfer plus final validation time. The DONE crc field echoes the
   requested CRC; status zero means that value matched the computed CRC.
6. Host verifies DONE status/length/CRC/validity and sends `X`. If the rate
   changed, both ends restore the console rate. Until X or 5s idle, the board caches
   DONE and replays it for a duplicate final packet. A 5s receive idle timeout
   invalidates the partial PSRAM pack. Recovery can take up to 10s across both
   receive and replay windows. Reconnect at the configured console rate.

Only the host tool imports pyserial, and only for a real upload. Selftest and
all build/test operations avoid opening COM ports. Install dependencies
separately if needed; this repository's offline checks do not install anything.
The upload request defaults to 1 Mbaud on legacy firmware and uses the console
rate when it is already higher. Actual board and host rates include different
startup/finalization intervals, so retain both reported values.

**X2 destination.** `ASSET LOAD <size> <crc> [baud] xflash` speaks exactly this protocol; steps
1-4 are unchanged except that each accepted chunk is **programmed into the external flash
before it is acknowledged** (erasing ahead as the write pointer needs it, up to 64 KiB blocks in
about 0.1-2 s, well inside the host's 2 s retry window and the board's 5 s idle timer). Step 5
becomes: read the whole pack back, check the announced CRC, validate header, manifest,
entry CRCs and block tables, commit the envelope; `ASSET DONE` carries
`dest=xflash xflash_valid=<0|1> program_ms erase_ms verify_ms entries seq xf_hz` instead of
`psram_valid` and, on failure, `reason=`. A flash program/erase error ends the transfer
immediately (the host's retries would otherwise re-program a range that may already hold
data). The PSRAM pack and its retained header are not touched.

### A2 board procedure (reviewer only)

Flash with `powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -Serial LS4205DO`,
then open COM17 at the [configured rate](#console-baud), 8N1. Run the complete sequence in
[docs/assets.md](assets.md#a2-board-playback-offline-implemented-board-measurements-pending):
LIST and each VIDEO from flash; COPY and repeat from PSRAM; assets scene/BENCH
in both sources; build the detailed Mandelbrot clip at 15 FPS and upload it
using `python -B tools/packload.py COM17 build/detailed15.bin`. The documented
local conversion produced 4,385,242 B (the earlier reviewer projected ~5.5 MB);
it fits PSRAM but cannot fit this 3,117,056-byte app slot.

Expected standard LIST is four entries: v_motion/v_sparse VIDEO, 150 frames
at 30/1; a_icon RGB565A8 ANIM, 45 frames; i_logo native RGB565 IMAGE. PLAY of
one loop prints frames=150, errors=0, positive decode/wait times and achieved
FPS <=30 (rounding aside). COPY prints positive copy_us/MB/s and psram_valid=1.
BENCH prints three `scene=assets` LV rows, render us/FPS and source lines.
The uploaded VIDEO prints 75 frames at 15/1, errors=0, and valid PSRAM.
Timing measurements are valid without an attached panel; pixel correctness
still requires a later panel check. Require positive pool/heap free, LVGL
stack minimum free >=1024 B and console stack headroom throughout. Test a
corrupt chunk retry and interrupted upload recovery before accepting the loader.

No board was accessed during A2 implementation. Fill the results tables in
assets.md with measured flash/PSRAM decode times and FPS; prefetch/staging is
deferred until those measurements show a need and demonstrate a benefit.

## F3 input and interactive setpoints

Since FS1 the firmware boots in `live` (the benchmarks select `sweep` and
`realistic` themselves; the simulator still defaults to `sweep`). In `live` the
first input does not switch the demo off: a speed turn sets the fan PWM. Turn changes the focused
value directly; click cycles **speed -> mode -> heat -> speed**. Speed is
clamped to 0..100%, heat to 0..3; mode cycles OFF/COOL/WARM/HOT in either
direction. These are independent POC setpoints, not heater safety logic.
`ui_ctrl` contains the LVGL-free clamping/cycling rules; `ui_fan` owns and
renders the active model. Demo frames supply setpoints through the same
renderer. The first input keeps the displayed values and switches demo off;
the icon continues at the selected speed (720 degrees/s at 100%). At 0% it
stops. In manual operation the selected speed/mode label is teal; heat focus
adds a teal border inside the three small heat segments. Demo styling stays
unchanged for the render comparison. Temperature is the last demo value,
not a sensor reading. The setpoints have no persistent storage in F3.

The LVGL group contains the arc, mode label and first heat segment. The fan
implements direct edits and click-next itself, so users do not have to toggle
LVGL's usual navigate/edit mode. Windows arrow keys and Enter reach this same
group using a single bubbling key handler. P toggles the performance overlay,
B changes the scene, as before. Target input is a registered
`LV_INDEV_TYPE_ENCODER`: its read callback drains events in the LVGL task and
applies that same policy, returning a neutral LVGL sample to prevent duplicate
default encoder handling.

The priority-1 input task samples every 5 ms, independently of rendering or
LCD pause. Each button requires 25 ms of stable level. A short release gives
one step; a held press gives exactly one click after 600 ms of debounced hold
and no release step or auto-repeat. Simultaneous buttons are independent.
The EC11 switch gives one click on short release or at the hold threshold.
There are no GPIO ISRs and no LVGL calls in the input task.

All events enter one 16-entry SPSC ring using C11 release/acquire atomics;
the target build asserts that unsigned atomics are always lock-free. Console
injection uses static RTOS request/reply mailboxes to the input task, keeping
it the sole producer. Overflow drops the newest event and increments a counter;
an injected event that cannot be queued returns ERROR. Input during LCD pause
waits in the ring until resume (an INPUT query explicitly drains it). Live
input also stops a running demo during a bench/profile capture; discard such
captures. Use INPUT for setpoint state, LV STATS for timing. Querying alone
does not stop the demo.

| Console command | Result |
|---|---|
| `INPUT` | Encoder enable/raw count/double-transition flag, raw button and push levels, queue depth, lifetime accepted/consumed/dropped, input task stack watermark, followed by STATE |
| `INPUT +<n>` / `INPUT -<n>` | One signed turn event, n = 1..1000; reports state after consumption |
| `INPUT CLICK` | Move focus once and disable demo |
| `INPUT LONG` | Alias for CLICK, matching a physical long press |
| `LV DEMO off` | Stop changing values; continue the icon at the current speed |

Commands are case-insensitive; extra arguments, zero steps and out-of-range
steps are errors. `INPUT` state ends in e.g.
`STATE speed=10 mode=3 heat=2 focus=speed demo=off`.
`raw` is the unsigned hardware counter (wraps at the detected counter width),
not a detent total. Counters are cumulative modulo 2^32. At a quiet console
expect queued=0, accepted=consumed, dropped=0 and buttons=0,0 / push=0.

EC11 is opt-in because J15/J18 may still be fitted. With the wiring in
[hardware.md](hardware.md), build:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -Clean -MakeVariables CC35_ENCODER=1
```

Default `CC35_ENCODER=0` ignores the phases/push entirely; on-board buttons and
INPUT still work. No electrical presence detection is attempted. GPT1's QDEC
setup is adapted from doom's register driver because the SDK timer driver
has no QDEC support (already documented in reference chip-limit #14). The
1 MHz sampler and requested 256-sample filter are retained; the TRM only
guarantees the filter in capture mode, so QDEC filtering is unverified. Four
counts per detent is a starting value to verify with the actual EC11.

Simulator examples (Win32 Debug, built by check.ps1):

```powershell
build/host/Debug/spi_sim.exe --demo off
build/host/Debug/spi_sim.exe --dump 1234 build/input.bmp --demo off --input '+5,+5,click,-1,click,+2,click' --print-state
```

The second command prints exactly
`STATE speed=10 mode=3 heat=2 focus=speed demo=off`. Script steps are applied
in order at time zero, before the first demo frame; malformed scripts fail.

### F3 board review (implementation used no hardware)

After reviewing/flashing the default signed image with the existing procedure,
open **COM17 at the configured rate, 8N1, no flow control**, reset, and leave the
physical controls untouched during this remote test:

```text
LV PERF 0
LV SCENE fan
LV DEMO off
INPUT -1000
INPUT +5
INPUT +5
INPUT CLICK
INPUT
```

Read `mode=m` in that STATE row. Send `INPUT -1` for m=1, `INPUT -2` for
m=2, `INPUT -3` for m=3, or `INPUT +4` for m=0. This one event sets mode=0.
Continue:

```text
INPUT -1
INPUT CLICK
INPUT -1000
INPUT +2
INPUT CLICK
INPUT
LV STATS
```

After reset focus starts at speed. The -1000 commands normalize speed/heat;
mode arithmetic wraps, so its normalization uses the query above. Expected final state is
`speed=10 mode=3 heat=2 focus=speed demo=off`, with encoder=0, raw=0, double=0,
buttons=0,0, push=0, queued=0, accepted=consumed=10, dropped=0. The fan rotates
slowly; speed stays 10. Wait two seconds before LV STATS: require demo=off,
positive frames/render time, errors=0, positive pool_free, pool_high<65536 and
LVGL stack_free_min>=1024. With PERF hidden and no input, each changed-icon
frame is one 40x40 rectangle: **bands/frame=1.000, bytes/frame=3200** after
the initial full/input redraw window is cleared by the first STATS query.
Query STATS again after two seconds for that settled window. At very low
speeds some 16 ms intervals may have no integer-angle change.

Then send `INPUT -1000`, query LV STATS to clear the change, wait two seconds,
and query again: speed=0, frames=0, fps=0, bands/bytes=0 (no overlay/touch input).
`INPUT +1000` clamps speed to 100; `INPUT CLICK` focuses mode. Test
`INPUT +0`, `INPUT +1001`, `INPUT CLICK extra`: all must print ERROR without
altering state. `LV DEMO realistic`, then `INPUT +1` must switch demo off;
subsequent INPUT queries show stable values. `LV DEMO sweep` restarts animation.

For someone at the board, repeat the remote normalization sequence through
the final INPUT, then send `INPUT -1000`: speed=0, mode=3, heat=2, focus=speed.
Record accepted count C. Short-press BTN-1 twice and BTN-2 once (at least
25 ms down/up): INPUT must show speed=1, accepted=consumed=C+3, dropped=0.
Hold either button for at least 650 ms and release: focus=mode, with exactly
one further event and no speed step. Short BTN-2 now cycles mode 3->2.
Long-press once more focuses heat; short BTN-1 raises heat 2->3. Check the
highlight moves and the icon never resets on clicks. Both raw button levels
return to 0 after release.

With an EC11-enabled image, INPUT reports encoder=1. Turning one detent should
produce one step (reverse wiring swaps direction); raw changes by four phase
counts, including across wrap. The push switch gives exactly one click on a
short press or long hold. Unplugging the contacts leaves pull-ups high and
must not generate events. Test while rendering and during LCD pause/resume;
verify queue overflow is counted if the pause is deliberately filled. Check
MEM and both task/stack margins before accepting hardware. No exact M33
render-time or runtime-memory guarantee is inferred from host results. INPUT
reports the new input task's minimum free stack bytes out of 2048; require
at least 512 free bytes there as well as the existing LVGL/console margins.

## F2 board test procedure for Claude

No hardware was accessed during implementation. Run these steps on board #2X:

1. Check wiring against `docs/hardware.md`; leave any debugger session detached
   and close all COM17 consumers. From this worktree run:

   ```powershell
   powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -Serial LS4205DO
   ```

   Expect successful programming of LS4205DO. Open **COM17 at the configured rate,
   8 data bits, no parity, 1 stop bit, no flow control**, and reset physically.
   Expect the F2/LVGL banners above, a timebase near 160,000,000 Hz, positive
   memory free counts and prompt. The dark 240x240 fan screen should animate
   speed, arc, temperature, heat segments, mode and the small fan icon.

2. Send commands in this order. Wait **at least two seconds** before each
   `LV STATS` so the window contains useful data:

   ```text
   HELP
   MEM
   LV PERF 0
   LV SCENE fan
   LV MODE dtcm8s
   LV STATS
   LV MODE dtcm8c
   LV STATS
   LV MODE dmem16
   LV STATS
   LV PERF 1
   LV PERF 0
   LV BENCH 5
   LV SCENE full
   LV BENCH 5
   LV STATS
   ```

   All three modes must show the same fan design with smooth complete updates,
   correct colors and **no alternate dark columns, stale bands, tearing from
   buffer reuse, corrupted text or hangs**. dtcm8s renders swapped bytes and
   dtcm8c swaps native pixels; both must look like dmem16. Merely seeing `LV OK`
   is insufficient. Wrong byte order gives grossly wrong colors; accidentally
   using 16-bit DTCM DMA produces alternate dark pixels/vertical stripes.
   `LV PERF 1` shows FPS/CPU overlay; 0 removes it and pauses its timer.

   Bench prints a header and three table rows, in dtcm8s/dtcm8c/dmem16 order,
   for each demo profile, after about 32 seconds for fan N=5 (16 seconds for
   full). Each row also includes `idle_pct` and `demo`. The F2 row shape was:

   ```text
   LV dtcm8s scene=full window_ms=50xx frames=... fps=... bands/frame=8.000 bytes/frame=115200 render_us=... wait_us=... swap_us=0 task_busy_pct=... pool_used=... pool_free=... pool_high=... stack_free_min=.../12288 errors=0
   ```

   Fan bands/bytes vary with animation phase and are usually smaller than
   full-screen. Full is six moving color bars: **8.000 bands/frame and 115200
   bytes/frame in every mode**, positive render and wait time, swap=0 for
   dtcm8s/dmem16 and positive for dtcm8c, errors=0. At 40 MHz the full-screen
   wire floor is 23,040 us / 43.40 FPS; higher measured FPS signals a transfer
   or timing fault. Record all rows rather than assuming a winning mode.
   The fan bench also prints how to request the full comparison. Mode/perf
   settings are restored after bench; scene stays as selected.

3. Verify ownership and the existing transport commands:

   ```text
   LV SCENE fan
   LV PAUSE
   LCD TEST
   LCD SRC dtcm8
   LCD SRC dtcm8c
   LCD SRC dmem16
   LCD BENCH 5
   LV MODE dtcm8s
   LV RESUME
   LV MODE dtcm8s
   LV STATS
   LCD FILL F800
   LV RESUME
   MEM
   ```

   PAUSE freezes updates. Every LCD command confirms LVGL is paused and then
   emits F1's `LCD OK`/bench output. TEST/SRC show the F1 bars/border/corners
   described below; all three pictures must match. MODE while paused must
   print `ERROR LV RESUME before LV MODE`; RESUME restores the complete fan
   without reboot. FILL is solid red and remains until RESUME restores UI.
   Also test lowercase commands, `LV MODE bad`, `LV BENCH 0`, `LV BENCH 61`,
   `LV PERF 2`, and `LV STATS extra`: invalid requests print ERROR and leave
   the console usable. `LV BENCH` without an argument defaults to five seconds.

4. Repeat the fan/full benches and PERF toggles for several minutes, ending
   with `LV STATS` and `MEM`. Pool usage must settle after scene changes;
   lifetime pool high-water must stay below 65536, and free space must remain
   positive. Record stack minimum free in **bytes** for both tasks; require
   at least 1024 bytes free in the provisional LVGL stack before accepting
   the 12 KiB choice. Any stack overflow LED/hang, shrinking pool free count,
   increasing transport errors, or incomplete redraw is a failure to investigate.
   Do not shrink stack/pool reservations using host measurements.

## F4 window commands, streaming and raw transport measurement

Commands now use bounded polled FIFO writes, including initialization; pixels
still use the existing SDK callback DMA path and unchanged memory/order policy.
Every DC transition waits for **TFE and !BUSY**, draining RX until empty. Each
phase queues at most four bytes. Both idle/RX-drain and TX-space polls allow
at most 1,048,576 unsuccessful iterations and return through the not-ready
transport-error path on exhaustion. At 160 MHz even one cycle/iteration allows
6.55 ms, more than 32 16-bit words at the minimum 100 kHz (5.12 ms).
Interrupts stay enabled, so this is an iteration bound, not a preemption-proof
wall-clock deadline. On failure the module is disabled without changing DC or
DSS on a potentially shifting word; `LCD INIT` / LVGL recovery reinitializes it.
The pre-existing DMA semaphore wait is unchanged and remains unbounded.

SDK 10.20.00.39 evidence (`source/ti/drivers/spi/SPIWFF3DMA.c`):

- `498-509`: final completion clears **both DMACR request enables** before
  posting the callback SWI. No new transaction is queued by our callback.
- `801-808`: the driver enables DMATX/DMARX and RXOVF interrupts; these masks
  survive normal completion. The polled path saves IMASK, masks this SPI only,
  checks DMACR is zero, clears polled event flags, then restores IMASK. It
  holds `PowerWFF3_DISALLOW_SLEEP`, balanced on every exit.
- `1020-1131`, `1339-1363`: ordinary DMA setup connects/configures RX from
  RXDATA into our explicit DMEM buffer; **it does not flush stale RX**.
  `1181-1210` flushes FIFOs at initialization/error, not every transaction.
  Therefore the polled path drains RX itself before DMA is allowed again.
- `1196-1243`, `1728-1740`: SDK configuration writes DSS while disabled.
  `hw_spi.h:1346-1385` defines read/write DSS and its 8/16-bit encodings.
  Commands temporarily select DSS=7 with EN=0, then restore DSS=15 for a
  dmem16 handle. The SDK object's dataSize, DMA channel word size, clock and
  HWCSN are untouched. No command closes/reopens SPI. Real pixel-mode changes
  still reopen via the SDK to configure DMA widths safely.
- `1260-1280`, `1567-1584`: enabling the controller precedes pad muxing. The
  first polled command after open follows that order too. `183-210` explains
  the avoided close cost: Hwi/Swi teardown, pin release and power dependency.

The portable `st7789_window_plan` opens columns exactly as requested but opens
rows **from y through panel height - 1**, with offsets applied only when encoding
the real command. Successful DMA completions advance a pixel cursor. A later
window with identical columns, all previous requested pixels completed, and y
equal to that cursor at a row boundary continues RAMWR without commands. It
drains any in-flight DMA before making the decision. The caller's new width *
height remains the write limit. Reaching the panel bottom never wraps into a
continuation at row zero. A skipped video band or changed columns starts a new
cheap window. LVGL/video callers retain their window and payload calls.

Invalidate on every command, init, SPI-Hz request, fill, transport error and
real 8/16-bit reopen. Incomplete caller windows also invalidate (including
mid-row cursors); failed validation cannot leave a reusable stream. Fill
invalidates both before its window and before its separate transfer loop.
Temporary DSS changes restore the same handle without a reopen or panel
command, preserving RAMWR. An initial pixel-mode reopen deliberately loses
continuation until the next real window; steady dmem16 bands still continue.

`windows_cmd` and `windows_continued` are cumulative uint32 counters, appended
to `LCD OK`, `LV` stats/bench rows, `ASSET PLAY` and audio-backed `ASSET AV`
rows. `LCD COUNTERS RESET` resets only these counters, not the stream. They
are not reset by `LV STATS`; compare snapshots for a per-capture count.
Video-only `ASSET PLAY` also appends system `idle_pct`; `ASSET AV` appends
`spi_wait_us/frame` (DMA wait only, excluding commands/decode). Existing fields
keep their names and order. `LCD HZ <hz>` is an alias of `LCD SPEED <hz>`.

`LCD RAW [frames]` defaults to 30, range 1..1000, and prints six lines: dmem16,
dtcm8, dtcm8c, each with `win=frame` and `win=band`. Both buffers are filled
once per mode outside timing; dtcm8c is swapped there too. No rendering or
swapping happens inside timing. Each timed frame sends seven 34-row bands
and one two-row band and waits for the last DMA. `window_us` averages only
time in set_window, after the previous DMA was drained explicitly; it excludes
previous payload wire time. `frame_us` includes all waits/submission/window
work. `switch_us` sums measured frame-size setup cost per frame. `MB/s` is
decimal payload rate; `wire_pct` is 100 * (115200 * 8 / actual_hz) / frame time.
The band variant automatically exercises continuation in the new driver.

Board results (2026-11-18): `wire_pct` 98.9% in every mode, a real window
~25 us, a continued window ~4 us. See
[benchmarks.md](benchmarks.md#f4-window-commands-and-wire-rate-board-2x-2026-11-18).
Host tests cover full-frame/narrow continuation, skipped/different columns,
short/mid-row writes, the bottom edge, every invalidation reason and the
poll-budget exhaustion paths.

## Transport contract

`st7789_write_async(px, n, order)` takes a **pixel count**, with exactly one
outstanding write. Keep the source unchanged until `st7789_wait()` returns.
Set a window first; writes cannot exceed its remaining pixels. Commands and
chunk advancement run in the owning task; the completion callback posts a
static semaphore with the same ISR-yield handling as the reference.

| Source | `ST7789_ORDER_NATIVE` (CPU RGB565) | `ST7789_ORDER_WIRE` (high byte first) |
|---|---|---|
| Aligned DMEM | Direct 16-bit SPI DMA | Direct 8-bit SPI DMA |
| Aligned DTCM | CPU swap/stage into DMEM, then 8-bit DMA | **Direct 8-bit SPI DMA** |
| Flash / PSRAM / unaligned | CPU swap/stage into DMEM, then 8-bit DMA | CPU stage into DMEM, then 8-bit DMA |

No path ever requests 16-bit DMA from DTCM. The maximum pixel chunk is
8,191 pixels / 16,382 bytes, below the SDK's 16,383-byte job limit and preserving
whole pixels. TX staging and explicit RX storage remain in DMEM.

Address classification uses **linker-exported half-open bounds**:
DTCM `[0x20000000, 0x2000ffff)`, DMEM `[0x28000db0, 0x28080000)`.
The ET configuration generates memory mode 0, DTCM=64 KiB, ITCM=32 KiB;
the linker retains the reference/SDK's conservative final DTCM byte exclusion.
The low DMEM boot/connectivity prefix is excluded. Range checks avoid pointer
addition overflow and require halfword alignment. The audit verifies the
generated memory mode, DTCM size, DMA channels and all `.internalRAM` inputs.

The DTCM and DMEM ping-pong pairs each occupy **32,640 bytes**. Each band is
**34 rows / 16,320 bytes**, giving seven full bands plus a final two-row band.
Fill/render the next buffer while the previous DMA runs, wait, then submit.
Both pairs and driver staging have dedicated audited input sections.

`st7789_swap_inplace()` handles leading halfwords, word pairs and odd tails.
The target pair loop uses CMSIS `__REV16` and alias-safe 32-bit loads/stores;
it runs from CRAM through `.TI.ramfunc` / startup BINIT copying. The host
reference checks the same pair operation and tail/alignment cases.
`st7789_switch_us()` measures cumulative frame-size setup cost since the last
window setup: temporary DSS changes plus any actual pixel-mode SDK reopen.
Continuation needs neither commands nor a frame-size change.

## Console

Commands are case-insensitive. Lines are bounded to 127 characters; overlong
lines are rejected through the next newline. Backspace and CR/LF are supported.

| Command | Result |
|---|---|
| `HELP` | List commands |
| `MEM` | Static DTCM/DMEM used/free; FreeRTOS heap current/minimum free |
| `LCD INIT` | Reset panel and restore defaults: 240x240, MADCTL=00, inversion=1, offsets=0/0, 40 MHz |
| `LCD TEST` | Five bars, one-pixel border, red/green/blue/white corner markers, using dmem16 |
| `LCD FILL <hex>` | Solid native RGB565 color |
| `LCD SRC dmem16` | Same test picture via native DMEM + 16-bit DMA |
| `LCD SRC dtcm8` | Same picture rendered directly in wire order in DTCM + 8-bit DMA |
| `LCD SRC dtcm8c` | Same picture rendered native in DTCM, REV16 swapped, then 8-bit DMA |
| `LCD BENCH [frames]` | Default 30, range 1..1000; all three paths with the same gradient |
| `LCD RAW [frames]` | Default 30, range 1..1000; six transport-only lines, frame/band windows per mode |
| `LCD COUNTERS RESET` | Zero cumulative window command/continuation counters |
| `LCD MADCTL <hex>` | Reinitialize with chosen orientation/RGB-BGR bits |
| `LCD INVERT 0\|1` | Reinitialize inversion setting |
| `LCD OFFSET <x> <y>` | Reinitialize RAM offset, rejecting out-of-RAM windows |
| `LCD SPEED <hz>` / `LCD HZ <hz>` | Request 100 kHz..40 MHz; report actual divider-derived clock |

Each successful LCD command prints `LCD OK`, configuration, actual clock and
switch time. At boot expect build ID/date/time, board/flash/PSRAM configuration,
`TIMEBASE`, `LCD INIT OK`, memory summary, help and prompt. The build ID is
HEAD's short SHA; it does not imply the worktree has been committed.

`BENCH` prints `frame_us`, decimal effective `MB/s`, `render_us`, `swap_us`,
`switch_us`, `band_rows=34` and `actual_hz`. Time covers window setup,
rendering, optional swap, DMA submission/wait and frame switches; render/swap
are cycle-counter intervals around CPU work (interrupt costs can be included).
No console output occurs inside the frame loop. Totals are 64-bit and sampled
per frame to avoid the 32-bit cycle counter's 26.84 s wrap at 160 MHz. Power
policy is disabled/restored around the benchmark to preserve the reference's
SysTick/DWT timing across DMA waits. Swap time should be zero for dmem16/dtcm8
and positive for dtcm8c. These are synthetic rendering costs, not LVGL results.
The first band of each BENCH frame renders while DMA is idle, so its rendering time is not overlapped.

Wire-only theory at 40 MHz: **5.000 MB/s**, **23,040 us/frame**, **43.40 FPS**.
A full 34-row band takes 3,264 us; the final two rows take 192 us. Real frame
time should be greater because of commands, driver gaps and CPU work. The
relative mode ranking and actual swap/render times require the board.

## F1 transport procedure for Claude (also valid under F2)

1. Connect the 240x240 CS-equipped panel using [hardware.md](hardware.md).
   Close every COM17 consumer before programming; leave the debugger detached.
   Review `build/fw/memory.json` and the signed artifacts, then run:

   ```powershell
   powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -Serial LS4205DO
   ```

   Expect the programmer command to target LS4205DO and finish successfully.
   This is the minimal application's layout, not the reference stored-data
   layout; preserve any desired old data separately before replacing it.

2. Open **COM17 at the configured rate, 8N1, no flow control**, then reset physically.
   Expect the F2 build/configuration banner, `TIMEBASE` near 160,000,000 Hz,
   `LCD INIT OK`, positive memory/heap free counts, help and `> `. The panel is
   initialized and shows the animated fan. LCD commands pause LVGL first;
   send `LV RESUME` afterward to restore the fan.

3. Send, in order:

   ```text
   HELP
   MEM
   LCD INIT
   LCD TEST
   LCD FILL F800
   LCD FILL 07E0
   LCD FILL 001F
   LCD SRC dmem16
   LCD SRC dtcm8
   LCD SRC dtcm8c
   LCD BENCH 30
   MEM
   ```

   HELP lists the commands and MEM prints static used/free plus heap current/
   minimum. INIT reports `actual_hz=40000000`. TEST shows red, green, blue,
   white, black vertical bars, a 1-pixel white border outside the corner
   markers, and 12x12 corner markers: red TL, green TR, blue BL, white BR.
   FILL commands give solid red, green and blue. All three SRC images must be
   visually identical, complete, and stable, each returning `LCD OK`.
   **Failed dtcm8** can show alternate dark-pixel vertical stripes, garbled
   bytes, missing bands or wrong colors; a hang/no completion is also a failure.
   Do not accept `LCD OK` alone as proof of correct DMA.

   BENCH displays a full gradient and emits one line per path with 34-row bands,
   positive frame/render times, 8/16-bit switch costs, and swap time only for
   dtcm8c. Compare throughput against the wire bound above. Record every line,
   heap minimum and visual result for F2; MEM's static counts should not change.

4. Exercise runtime controls, drawing TEST after every adjustment:

   ```text
   LCD MADCTL 08
   LCD TEST
   LCD MADCTL 00
   LCD INVERT 0
   LCD TEST
   LCD INVERT 1
   LCD MADCTL 80
   LCD OFFSET 0 80
   LCD TEST
   LCD INIT
   LCD SPEED 20000000
   LCD BENCH 5
   LCD SPEED 40000000
   LCD TEST
   ```

   MADCTL 08 swaps red/blue relative to 00. Inversion changes color response;
   restore the setting with correct colors. MY=80 plus Y=80 should give a
   complete vertically reversed image without clipping; INIT restores defaults.
   SPEED reports 20 MHz then 40 MHz; the 20 MHz wire floor is 46,080 us/frame.
   A 40 MHz result much faster than 23,040 us indicates a timing/transfer bug.
   Also try lowercase `lcd test`, invalid `LCD FILL 10000`, `LCD BENCH 0` and
   `LCD OFFSET 0 81`: valid lowercase works, invalid inputs print ERROR and
   preserve a usable console (the offset must be tested with default MADCTL).

## Evidence and limitations

F2 final clean build (2026-11-17, default dtcm8s / LVGL_FAST_MEM=0):

| Region/artifact | Used | Free / capacity |
|---|---:|---:|
| Signed application | 286,472 B | 3,117,056 B slot; 2,830,584 B spare |
| Linker FLASH code/constant/load sections | 279,780 B | 2,836,252 B free |
| DTCM | 53,784 B | 11,751 B free |
| DMEM | 152,848 B | 367,936 B free |
| CRAM | 2,208 B | 30,560 B free |
| PSRAM | 0 B | 8,388,608 B free |
| LVGL code + constant data (including fonts) | 238,452 B flash | -- |
| Montserrat 14 / 20 / 48 | 13,649 / 21,803 / 96,729 B flash | 132,181 B total |
| Shared UI code + constants | 1,492 B flash | -- |

The module totals count linked code/constant inputs, excluding section padding,
runtime allocations and debug information. LVGL's non-font portion is 106,271 B.
The large 48-point font is deliberately unchanged from the simulator.

| Allocation | Placement / address | Bytes |
|---|---|---:|
| Shared F1/LVGL DTCM bands, two buffers | DTCM `.dtcm_dma`, 0x20000000 | 32,640 |
| FreeRTOS heap (includes console's 4,096 B stack and kernel allocations) | DTCM `.bss` | 16,384 |
| Remaining globals, runtime data, alignment | DTCM | 4,760 |
| LVGL built-in pool | DMEM `.internalRAM.bss.lvgl`, 0x28000dc0 | 65,536 |
| Shared F1/LVGL DMEM bands | DMEM `.internalRAM.bss.bands`, 0x28018e60 | 32,640 |
| Driver TX/RX staging + async state | DMEM `.internalRAM.bss.lcd`, 0x28010dc0 | 32,928 |
| Static LVGL task stack | DMEM `.internalRAM.bss.lvstack`, 0x28020de0 | 12,288 |
| Console reply staging (historical F2) | DMEM `.internalRAM.bss.lvresponse` | 2,048 |
| Startup/ISR stack | DMEM `.stack` | 2,048 |
| Other SDK/UART data/alignment | DMEM | 5,360 |
| SDK ramfuncs, REV16 helper and RAM vectors | CRAM | 2,208 |
| LVGL fast-code cost with default flag 0 | CRAM | 0 additional |
| LVGL/UI/font instructions and constants | flash XIP (module totals above) | 239,944 |

Runtime MEM reports DMEM used=152,864/free=367,920 because it includes the
16-byte leading alignment gap. DTCM map/runtime counts agree. The
console task stack is charged to the RTOS heap above, not counted twice. Runtime
LVGL pool and both stack high-water values still require board measurement.
`LVGL_FAST_MEM=1` was measured on board #2X afterwards and is now the
default (`docs/benchmarks.md`).

Win32 Debug host bench, **120 measured frames, 34-row bands, two buffers**:

| Scene | Format | Render/capture us min / avg / max | Bands/frame | Bytes/frame |
|---|---|---:|---:|---:|
| fan | rgb565 | 109.50 / 359.73 / 879.70 | 2.750 | 12,532.217 |
| fan | rgb565s | 102.30 / 340.88 / 793.10 | 2.750 | 12,532.217 |
| full | rgb565 | 454.20 / 490.00 / 665.70 | 8.000 | 115,200 |
| full | rgb565s | 446.40 / 494.55 / 779.80 | 8.000 | 115,200 |

Host timings include synchronous frame capture, exclude scene update and have
no simulated SPI wait. They demonstrate scene/band/byte-order parity, not the
target's performance ranking. Raw output is `build/host/f2-bench.txt`.

`build-fw.ps1 -Clean` builds/signs with **0 project and 0 generated/SDK
warnings**, and its map/slot audit passes. `check.ps1 -Clean` passes **3/3
simulator tests + 3/3 firmware host tests** at Win32 `/W4 /WX` for our code.
Tests cover deterministic captures, RGB565 format equivalence, default 34-row
and alternate band counts, argument validation, mode contracts, LV command
parsing, stats math and exclusive buffer handoff, plus the F1 driver helpers.
`flash.ps1 -DryRun` validates the manifest/command without touching hardware.

Actual secure boot, 8-bit DTCM DMA, visual correctness, error recovery,
stack/pool headroom and mode ranking await the board procedure above. CPU
task-share timing includes ISR/preemption and synchronous command overhead.
The SDK completion wait remains unbounded if no completion callback arrives.

Historical F1 clean-build snapshot (2026-11-17, before LVGL):

| Item | Used | Free / capacity |
|---|---:|---:|
| Signed application | 41,776 B | 3,117,056 B payload limit |
| ELF including debug | 497,748 B | -- |
| DTCM | 52,772 B | 12,763 B free |
| DMEM | 72,976 B | 447,808 B free |
| CRAM | 2,208 B | 30,560 B free |
| PSRAM | 0 B | 8,388,608 B free |
| FreeRTOS heap (included above) | 16,384 B reserved | Runtime free/minimum requires `MEM` |

Region counts above are from the linker map. Runtime MEM reports the contiguous
tail after the allocated linker group: DMEM used=72,992/free=447,792, because it
also accounts for the 16-byte alignment gap before that group. DTCM counts agree.
Compiler warnings: project **0**, generated/SDK **0**. Win32 tests **2/2** pass.

Host tests cover chunk limits, band size, overflow-safe/injectable address
classification, all memory/order DMA policies, swap alignment/tails, the full
test picture's wire order and actual console dispatch/validation with mocks.
Only a target build verifies TI headers/ABI, linker fit, CRAM execution
placement, SysConfig pins/channels, signing and exclusion of unwanted objects.
Only hardware can verify secure boot, physical wiring/offset/color settings,
the SDK's actual 8-bit DMA reads from DTCM, ISR scheduling, stack headroom and
the measured performance ranking. No hardware, network or secret-file access
was performed during implementation.

## SYS TASKS (`CC35_SYS_TASKLOG=1`)

The low-priority `sys_log` task handles stream output, including during
blocking `ASSET PLAY` commands. `SYS LOG <250..60000> tasks` enables per-task
telemetry, `SYS LOG <ms> tasks=scan` selects the comparison snapshot, and
`SYS LOG <ms>` restores the regular stream without any task snapshots.
`SYS LOG off` stops the stream. Successful commands reply `SYS LOG OK`. A build
without the feature rejects either task mode with an error.

```text
SYS TASKNAMES 1=lvgl 2=IDLE 3=Tmr_Svc 4=sys_log
SYS TASKS t=1250 dt=31250 susp_us=12 susp_max_us=19 1=2500 2=28437 3=0 4=313
```

Each task-mode request starts a fresh baseline and sends the name table
immediately. Later snapshots print the table if the set of IDs changes or
after 20 samples. Samples appear just before the corresponding `SYS t=` row.
`t` is the snapshot's milliseconds since the last `SYS RESET`. `dt` and each
task's interval runtime use 8 µs ticks. Both snapshot time fields come from the
same time read. An added task contributes its full counter and a deleted task
is absent. All task names printed by `SYS CPU`, `SYS MEM` and `SYS TASKNAMES`
replace whitespace, `=` and `:` with `_`. The regular `SYS t=` row includes
`fan_rpm` (cached 100 ms tach reading) and `fan_duty` (commanded percent).
`spi_bytes` and `spi_busy` contain the low 32 bits of
the cumulative display bytes sent and the cumulative SPI busy time in 8 µs
run-time ticks since `SYS RESET`. `spi_busy` includes the elapsed time of
any transfer in progress at the sample. Clients subtract consecutive
counters modulo 2³² and skip intervals where `t` goes backwards. The
`spi_bps` and `spi_pct` fields retain their since-reset averages.
The final three fields are `vgap_max_us`, the largest RTC video frame period
since the previous periodic line, `video_age_ms`, the RTC time since the last
video completion during a play, and `erase_ms`, cumulative time in completed
OTA slot preparation and cleanup brackets since `SYS RESET`. `SYS STATS`
reports the pending maximum without consuming it. Only a periodic `SYS LOG`
sample consumes it. Video age is zero outside a play and initially measures
from play start. See [the benchmark timeline](hardware-profile.md#d9b-media-and-ota-timeline)
for the wire format. The row fits in the 1,024-byte buffer with over 170 bytes
to spare at maximum field widths.

The cheap snapshot calls `vTaskGetInfo(handle, ..., pdFALSE, eInvalid)` for
registered live tasks with the scheduler suspended. This skips stack scans.
The create and delete hooks keep the registry current. A count mismatch
uses `uxTaskGetSystemState` for that snapshot and increments the lifetime
`tasklog_fallbacks` counter on the final `SYS CPU` row. `tasks=scan` uses
`uxTaskGetSystemState` every time. A snapshot that exceeds the 32-task buffer
is omitted. Formatting and UART writes run after the scheduler resumes.

`susp_us` measures from just after suspend to just before resume. It uses the
existing DWT cycle profiler when calibrated and available (one cycle, about
6.25 ns at 160 MHz, reported in whole microseconds). Otherwise it uses the
existing SYSTIM `TIME1U` register (1 µs). The snapshot timestamps and task
counters still use the 8 µs run-time counter. `susp_max_us` tracks the highest
snapshot time since the last task-mode request. The `sys_log` entry measures
the logger's CPU share as accounted by FreeRTOS at context switches.

The unsigned 16 MB demo link at `VERSION=0.5.0.1` adds 1,184 B of main FLASH,
256 B of DMEM for the 32-entry counter history, and 24 B of DTCM versus
`5088212` with the same build options. The snapshot uses another 256 B of
temporary storage within the existing 4 KiB logger stack.
[Linker map comparison](memory-map.md#gui4b-per-task-telemetry)

Run `py -3.14 tools/telemetry_cost.py --port <COM> --runs 3 --clip v_real --loops 6`
after `ASSET SRC psram` with the pack that contains `v_real` and `v_real_audio`
(`tools/packload.py <COM> build/demo-real-av.bin`). `v_real` is 5 s, so `--loops 6`
gives the 30 s, 900-frame play. The script runs each mode for 10 s idle and one play,
modes interleaved round by round. `panel_stream` runs `SYS LOG 500 tasks`
against both scenarios. `panel_poll` runs `SYS LOG 500` with `SYS CPU` at
1 Hz and `FAN STATUS` at 4 Hz. Both `panel_poll` and the GUI4 `syscpu4hz`
mode run only in the idle scenario because playback holds the console.

### Board result (2026-12-03)

Board #2X (16 MB W25Q12PW, probe `LS420DOM` on COM25), signed `0.5.0.1` built from
`f0b4d5d`, 4 Mbaud, `v_real` with audio, 6 loops (900 frames), 3 interleaved rounds.
CPU is 100 % minus the per-interval idle share; values are means of the 3 runs (spread
in brackets where it matters).

| Mode | CPU idle board | CPU during play | `sys_log` task | Scheduler suspended per snapshot, play (max) | video p99 |
|---|---:|---:|---:|---:|---:|
| `SYS LOG 1000` (reference) | 0.43 % | 29.42 % | | | 25.65 ms |
| `SYS LOG 250` | 0.77 % | 30.09 % | | | 25.75 ms |
| `SYS LOG 250 tasks` | 1.21 % | 30.37 % [30.15–30.55] | 1.19 % | 36 µs (51 µs) | 25.72 ms |
| `SYS LOG 250 tasks=scan` (aa7701c method) | 1.91 % | 30.93 % [30.88–30.98] | 1.80 % | 1,682 µs (1,705 µs) | 25.90 ms |
| `SYS LOG 250` + `SYS CPU` at 4 Hz (GUI4) | 2.55 % | (console blocked) | | | |

- Every mode played 900/900 frames with `over50`, `late`, `missed`, `dropped` and
  audio underruns at 0, and `min_ring` 3. `over33` was 375–382 in every mode (a
  property of the clip's 30 fps pacing, not of logging).
- The per-task line costs about 0.3 percentage points of CPU during a play over
  `SYS LOG 250` and keeps the scheduler suspended for 36 µs. The stack-scanning
  snapshot suspends it for 1.7 ms, 47 times longer, at 4 Hz during video. That is the
  difference that matters for latency: a media wake-up inside the window waits for it.
- Most of the logger's own 1.2 % is formatting and UART output of the two lines, not
  the snapshot (4 × 36 µs = 0.014 % of the time).
- The stream interval during a play averages 268 ms (max 302 ms) in all 250 ms modes,
  because `sys_log` runs at low priority while media is busy; it is the same without
  the task line.
- A panel recording on the same board (idle, then one RAM play) wrote 4 rows per
  second (median `interval_ms` 250) with group CPU, per-task CPU and fan filled in
  every idle and play row.

### Previous format (aa7701c)

Measured on board #2X, 16 MB demo preset, 2026-12-03. The two images differ only in the flag (0.7.0.0 off, 0.8.0.0 on).
Each run: `v_real` with audio, 30 s, `SYS LOG 250`, three runs per image (`build/ab_tasklog.py`).

| | flag off | flag on |
|---|---:|---:|
| Video frames played (of 900) | 895 / 900 / 900 | 900 / 895 / 896 |
| Frames over 50 ms (`over50`), underruns, late, missed | 0 | 0 |
| `cpu_idle` (cumulative) | 70 | 69 |
| CPU per 250 ms interval, mean | 29.9 % | 30.9 % |
| Stream interval, mean (min to max) | 256 ms (249-301) | 252 ms (247-300) |

Cost of the flag: about 1 percentage point of CPU (per-run means 29.9 versus 30.9, so it is larger than the run-to-run spread of
0.2) and no change in drops or audio. Some runs show 895 or 896 of 900 frames in the `SYS` counters while the board's own
`ASSET AV` line says `frames=900 late=0 dropped=0`. That happens in both images, so it is not the flag, and its cause is not
investigated. Not measured: Wi-Fi traffic during the stream, and runs longer than 30 s.

# FR1: flash IO with the Wi-Fi radio running

This is an opt-in destructive experiment on board #2X, not a relaxation of P2's
production policy. The default `CC35_FLASH_RADIO_TEST=0` image has no stress
command, task, buffers or runtime flash handle. Its SAVE/ERASE handoff and
one-way boot write window are unchanged. No hardware was used for implementation.
Board results and the verdict are at the end of this file.

FE1 extends this command with [audio erase measurements and a two-flash board procedure](erase-audio.md).

## Question and source evidence

doom chip-limits #7 adopted a conservative rule from shared secure-uDMA use;
it records a risk, not an observed failure from concurrent flash writes.
doom #1 records actual LCD/HIF contention. CPU bounce removes HIF's secure-uDMA
jobs but does not eliminate flash erase stalls or shared OSPI/PSRAM effects.
Our chip-limits #3 still requires interrupt-masked whole-cache flushes; #6
documents Wi-Fi join starvation. Join **before** starting I2S or a stress run.

Paths in this table are relative to `C:/ti/simplelink_wifi_sdk_10_20_00_39/`.
These are observations of the installed, read-only sources, not board results.

| File:line | Observation |
|---|---|
| `source/ti/drivers/xmem/XMEMWFF3.c:74,208,524,831` | One shared `writeMutex`; erase, ordinary reads and writes take it. This serializes HIF's redirected SDK XMEM calls with flash IO when bounce=0. |
| `source/ti/drivers/xmem/XMEMWFF3.c:1321-1331` | Each sector erase calls `FlashSectorErase` with interrupts disabled. The entire call time is an upper bound on the masked interval, including mutex wait/scheduling. |
| `source/ti/drivers/xmem/XMEMWFF3.c:1036,1046,1065` | The task's cited write critical section is in the **PSRAM** read/modify/write branch in this installed SDK. |
| `source/ti/drivers/xmem/XMEMWFF3.c:1072-1107` | The installed ordinary **flash** branch stages 256-byte pages and calls `FlashRead`/`FlashWrite` without an explicit `HwiP_disable` here. Do not claim every flash page masks interrupts on the basis of line 1036. Time each API call anyway; investigate lower-level/prebuilt behavior on board. |
| `source/ti/drivers/xmem/flash/FlashWFF3.c:183-196,604-620` | FlashWrite uses the secure channel; completion polls progressing/words-left. A stalled transfer may spin; the experiment cannot promise a STOP response inside an SDK call. |
| `source/ti/drivers/xmem/flash/FlashWFF3.c:400-419,1041-1047,1153-1175` | Erase enters STIG, disables OTFDE and switches OSPI; post-configuration restores PSRAM/OTFDE. Source comments also discuss stack accessibility and the first flash instruction fetch after switch-back. |
| `source/ti/drivers/net/wifi/wifi_platform/cc35xx/plat/hif.c:388,468` | HIF PSRAM staging calls XMEM write/read. Both stay redirected through our instrumented adapter in either build. Host DMA ownership is unchanged. |
| `examples/rtos/LP_EM_CC35X1ET/demos/ota_example/ota_server.c:402-416,465` | HTTPS data callback streams data through `psa_fwu_write`, counter-evidence to a blanket radio-up prohibition. |
| `source/ti/utils/FWU/psa_fwu.c:934-960` | That API reaches `XMEMWFF3_write(..., 0)`. This does not prove our layout/workload is safe. |
| `source/ti/devices/cc35xx/inc/hw_rtc.h:324-338` | RTC TIME1U runs on LFCLK; 1 us register resolution, 32-bit wrap about 71.6 minutes. It counts during masked interrupts. |
| `source/ti/drivers/UART2.h:461,474`; `source/ti/drivers/uart2/UART2WFF3.c:1144,1163` | Overrun event supplies the accumulated count; the test build enables this callback. It counts reported overruns, not lost characters. |

The TI contact's 2026-11-19 assessment motivates testing; it is not a measurement.
The wireless core/ROM is not fully visible in these sources. Whether it reads
the same external flash during normal operation, and arbitration during STIG,
remain questions for TI and the reviewer. CPU bounce does not answer them.

## Builds and ownership

Run each firmware build **sequentially in `build/fw`**, saving its log, map and
memmap output before starting the next. The normal build/audit checks still
apply, including DMEM free >=16 KiB and signed headroom >=64 KiB.

```powershell
powershell -ExecutionPolicy Bypass -File scripts/check.ps1
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1
powershell -ExecutionPolicy Bypass -File scripts/memmap.ps1 -Variant fr1-default
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables 'CC35_FLASH_RADIO_TEST=1'
powershell -ExecutionPolicy Bypass -File scripts/memmap.ps1 -Variant fr1-bounce -Document
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables 'CC35_FLASH_RADIO_TEST=1 CC35_WIFI_BOUNCE_CPU=0'
powershell -ExecutionPolicy Bypass -File scripts/memmap.ps1 -Variant fr1-stock
```

Both flags are validated 0/1 variables. `CC35_FLASH_RADIO_TEST=1 CC35_WIFI=0`
must fail with `CC35_FLASH_RADIO_TEST=1 requires CC35_WIFI=1` before configure.
Build and boot banners print both flag names/values; WIFI STATS prints the
actual bounce value. At 0 the bounce adapter calls the installed SDK XMEM
implementation; HIFRead/HIFWrite wrappers continue counting errors/calls.

The stress worker is a persistent, statically allocated priority-0 task. Its
TCB, one 4 KiB sector buffer and health snapshots live in DMEM.
Since FE1, the worker's 4,096-byte stack, live and published counters, and format buffer
live in DTCM. The console copies formatted output into its own UART buffer.
`fw_audit.py` checks both placements and the 16 KiB static DMEM margin.
Measure both task and console stack minima using SYS MEM after each row; require
>=1,024 B free. The report temporarily uses about 2.3 KiB of the calling stack.

Only the worker accesses its separate XMEM handle. Before opening it, it calls
the **same** `asset_flash_store_layout_valid()` check as P2, including NVS/key/app
boundaries. The handle spans physical `[0x0db000,0x21b000)` on 4 MB or
`[0x1b3000,0x2f3000)` on 16 MB, exactly `ASSET_STORE_REGION_BYTES=1310720`.
The core and each target
read/write/erase adapter independently enforce subtraction-based region bounds;
erase additionally requires one aligned 4 KiB sector. No raw flash writes exist.
The boot adapter's handle and write latch are not reused or reopened.

## Commands and verification

```text
FLASH STRESS <passes> [sectors] [gap_ms] [chunk]
FLASH STRESS READ <passes> [sectors]
FLASH STRESS STATUS
FLASH STRESS STOP
ASSET STORE
```

Passes: 1..10,000 (also bounds the 32-bit histogram counters). Sectors: 1..320,
default 320, starting at region offset zero. Gap: 0..60,000 ms, default zero.
Chunk: 256 (default), 1024 or 4096 bytes per XMEM write call. Sector gaps use
`vTaskDelay(pdMS_TO_TICKS(gap_ms)+1)` to cover partial ticks, never a busy wait.
No delay follows the final sector. STOP completes the current sector and any
pass-end sweep, then stops before the next sector. SDK calls themselves cannot
be cancelled. STATUS publishes the last completed boundary snapshot; it can
lag a long call. No output is produced per sector. Start and DONE are printed
by the worker; STATUS prints only on request. Starts refuse while running or
while a P2 handoff is pending. P2 SAVE/ERASE also refuse during stress, including
HTTP `/save`. Uploads remain allowed.

Before the first erase in RW mode, program the P2 magic at offset 0 to zero and
read it back. Failure stops the experiment without erasing. Only after confirmed
invalidation print `FLASH STRESS start ... store=invalidated reason=none`.
The current boot remembers invalidation, so `ASSET STORE` says
`ASSET STORE absent reason=stress_invalidated`. Before any RW run it reports
unchanged and refers to boot validation. READ never changes this state or flash.
The cached PSRAM pack can remain usable; stress does not corrupt that copy.
After reset the invalid/absent envelope falls back normally, never advertises
the pattern as a pack. The first pattern word of sector zero is always zero.

Each sector is erased, read/checked for FF, programmed with a pass/sector/word
offset pattern, then read/compared byte for byte. The mixed 32-bit word changes
with each coordinate (the invalid magic word is the intentional exception).
Every pass re-reads **all 320 sectors**, even for a shortened sector count:
selected sectors compare against their pattern; untouched sectors compare
against CRC32 baselines captured before mutation. This detects displaced writes.
READ captures CRC32 baselines without erasing/writing, reads selected sectors
each pass, then scans the entire region for changes. CRC32 is error detection,
not an authenticity guarantee. A verification failure is counted and testing
continues; an XMEM failure stops at once.

All data XMEM calls, including invalidation/readback, are timed with RTC TIME1U
(1 us register units). Elapsed time uses unsigned wrap deltas sampled at IO and
sector boundaries; no interval may exceed one timer wrap. Erase and write API
times are **upper bounds**, not measured IRQ-off traces. Mutex waits, preemption
and internal page splitting are included; a 4096-byte call can mask/unmask
multiple times in SDK variants. Reads have count/avg/max as well.

## DONE and STATUS fields

Each report is one `FLASH STRESS DONE key=value ...` line (or STATUS with the
same fields), no spaces inside values. Integers are decimal except `crc32`.

| Fields | Meaning |
|---|---|
| `mode`, `passes`, `sectors`, `chunk`, `gap_ms` | `rw`/`read`; requested configuration, not completed counts |
| `pass`, `sector`, `completed` | Completed whole passes; next sector index within pass; completed selected sectors total (a pass-end sweep may still be pending on IO error) |
| `bytes` | Successful read + write bytes, including baselines, sweeps and invalidation; excludes erase bytes |
| `verify_errors` | Mismatching bytes for erased/pattern comparisons, plus one per CRC mismatch or invalidation verification failure |
| `xmem_errors` | Failed data calls / rejected bounds, or one for layout/open failure |
| `erase_count`, `erase_avg_us`, `erase_max_us` | Erase calls (including failed calls), integer mean and maximum elapsed us |
| `erase_p50_us`, `erase_p99_us` | Nearest-rank estimates from 1 ms buckets, capped at the observed max. The overflow bucket starts at 128 ms and reports the observed max. |
| `write_count`, `write_avg_us`, `write_max_us` | Write calls, including the four-byte magic invalidation, mean and max |
| `read_count`, `read_avg_us`, `read_max_us` | Read calls, including baseline/sweep/invalidation reads, mean and max |
| `elapsed_ms` | RTC wall time through final sample, includes verification, task waits and gaps; excludes DONE serialization; open setup is excluded on normal starts |
| `running`, `stopped`, `invalidated` | Core active flag; STOP honored; this run confirmed invalidation. DONE has running=0. |
| `crc32` | CRC32 of the last full sector in the most recent sweep/READ, hex; zero if none yet |
| `wifi_up_before`, `wifi_up_after` | Association state at start/boundary/end (not a fresh SDK call or DHCP probe) |
| `wifi_disconnects` | Disconnect event count delta |
| `hif_errors`, `hif_reads`, `hif_writes` | HIF wrapper error/read/write deltas |
| `xmem_hif_errors`, `xmem_reads`, `xmem_writes` | Bounce-adapter error/read/write deltas (not stress IO) |
| `secure_calls`, `ns_overlap` | HIF XMEM secure-call delta; calls beginning while the nonsecure LCD bank was active |
| `audio_underruns`, `audio_recoveries`, `audio_errors` | Lifetime counter deltas, preserved across ordinary per-play stats resets in the test image |
| `min_ring` | Minimum fill reported by the current playback session |
| `erase_irq_max_gap_us`, `erase_irq_windows`, `erase_irq_services`, `erase_irq_skipped` | FE1 mode 2 only. Longest interval inside an armed erase window, windows armed, I2S IRQs serviced in those windows, and windows refused by the IRQ isolation check. |
| `lcd_spi_errors`, `lcd_frames` | SYS SPI error delta; completed LVGL refresh + video presentation records delta (excludes raw LCD bench/fill commands) |
| `lv_max_gap_before_ms`, `lv_max_gap_ms` | Absolute SYS longest refresh gaps at start/end, truncated ms, **not a subtraction of maxima**; an older larger gap can hide smaller new gaps |
| `lv_missed`, `uart_overruns` | SYS >16 ms refresh count delta; driver-reported UART RX overrun delta |
| `erase_hist0`..`erase_hist6`, `write_hist0`..`write_hist6` | Counts in [0,1), [1,5), [5,20), [20,50), [50,100), [100,200), [200,infinity) ms; exact edge belongs to higher bin |

Counter snapshots are read-only; don't issue SYS RESET, reopen UART, join/leave
or reset the board during a row. SYS RESET immediately before a row isolates
the longest-gap values. Lack of LVGL refreshes during A/V is distinct from slow
refresh: also inspect the clip's printed late/dropped/underrun report.

## Host traffic tool

```powershell
python -B tools/radioload.py <IP> --duration 900 --csv build/fr1-status.csv
python -B tools/radioload.py <IP> --duration 900 --upload build/fr1-av.bin --ping --csv build/fr1-rx.csv
```

The status, upload and optional ping loops run in separate threads. `--no-status`
disables GET; omitting `--upload` and `--ping` disables those channels. At least
one must be enabled. `--interval` is the GET pause (default 0.1 s), `--timeout`
is the per-request budget (default 5 s, capped to remaining duration). The server
is single-client, so a POST can queue a GET behind it; this is visible in latency.
The tool joins no networks and imports no serial/credential helper. It rejects
input/output paths containing a `secrets` component, including resolved paths.
Use an IPv4 literal. Each worker closes its connection and repeats until the
deadline; an in-flight system ping may take up to one extra second to finish.

CSV columns: `t_s` (monotonic start relative to run), `kind` (status/upload/ping),
`ok` (0/1), `latency_ms` (HTTP wall time or parsed ping RTT), `bytes` (POST body
bytes), `kb_s` (successful upload decimal KB/s), `timeout` (0/1), `error` (single
line). Rows are flushed as they arrive. The summary reports per-channel
count/ok/failures, GET avg/p95/max/timeouts, upload average KB/s, ping loss and
max RTT. p95 uses nearest rank. Each upload's KB/s is in CSV. Exit 0 requires
at least one answer on every enabled channel and zero failed probes; exit 1
records failures (including a board that stopped answering); exit 2 is a local
argument/file error. A busy board causing isolated timeouts also exits 1, so
inspect CSV before concluding it died. Localized ping output not recognized by
the parser is a recorded failure, not a claimed packet-loss measurement.

## Reviewer procedure (hardware actions for the reviewer only)

Resolve the offline build blockers below and require a fresh signed/audited
image before flashing. Never use the stale signed artifacts left by a failed
build. Keep the P2 layout; no factory reset or protected-storage programming.
For rows 1..7, build/flash:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables 'CC35_FLASH_RADIO_TEST=1'
powershell -ExecutionPolicy Bypass -File scripts/memmap.ps1 -Variant fr1-bounce -Document
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1
```

For row 8, repeat the entire matrix after building/flashing:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables 'CC35_FLASH_RADIO_TEST=1 CC35_WIFI_BOUNCE_CPU=0'
powershell -ExecutionPolicy Bypass -File scripts/memmap.ps1 -Variant fr1-stock -Document
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1
```

Capture the boot banner showing both values. On COM17, 115200 8N1, join first:

```text
WIFI JOIN <ssid> <password>
WIFI STATUS
WIFI STATS
SYS MEM
```

Expect WIFI UP and a DHCP address; use it as `<IP>` below. Joining may instead
be done by the owner's existing `tools/wifi.py`; radioload never reads joining
files. Close the terminal while that tool owns the port, then reopen it.

Prepare a non-secret A/V pack with host tools (before the runs):

```powershell
python -B tools/assetpack.py testpack build/fr1-av.bin --exe build/host/Debug/assetpack.exe --short --av
python -B tools/packpush.py <IP> build/fr1-av.bin
```

For every row issue `SYS RESET` just before starting the traffic and stress
command. Start traffic in a second host terminal before issuing stress. Use
20 passes initially; choose a longer tool duration if DONE has not yet arrived.
After DONE, wait for the traffic tool's summary, then use `FLASH STRESS STATUS`, `ASSET STORE`, `WIFI STATS`, `AUDIO STATUS`,
`SYS STATS`, `SYS MEM`. Save all UART/CSV output and subjective audio/LCD results.
During a run exercise STATUS and STOP once in a separate short preliminary run;
STOP must yield DONE with `stopped=1` and no partial next-sector erase.

The planned matrix is below. The measured results, including the substitutions
forced by M1b, are in [Board results](#board-results-2026-11-20).

| Row | Traffic command (in second terminal) | Console test |
|---|---|---|
| 1 idle, joined | No radioload process | `FLASH STRESS 20` |
| 2 status | `python -B tools/radioload.py <IP> --duration 900 --csv build/fr1-row2.csv` | `FLASH STRESS 20` |
| 3 status + RX | `python -B tools/radioload.py <IP> --duration 900 --upload build/fr1-av.bin --ping --csv build/fr1-row3.csv` | `FLASH STRESS 20` |
| 4 row 3 + A/V | Same as row 3, `--csv build/fr1-row4.csv` | `FLASH STRESS 20`, wait for start, then `ASSET PLAY av_motion 100` |
| 5a gap 20 | Same as row 3, `--csv build/fr1-row5a.csv` | `FLASH STRESS 20 320 20 256` |
| 5b gap 100 | Same as row 3, `--csv build/fr1-row5b.csv` | `FLASH STRESS 20 320 100 256` |
| 6 large call | Same as row 3, `--csv build/fr1-row6.csv` | `FLASH STRESS 20 320 0 4096` |
| 7 READ | Same as row 3, `--csv build/fr1-row7.csv` | `FLASH STRESS READ 20` |
| 8 stock HIF | Repeat every row above after bounce=0 build/flash; use distinct CSV names | Same commands |

**Row 4 limitation:** `av_player.c:73,116` explicitly interrupts a clip when
an upload becomes pending; HTTP uploads replace the PSRAM playback source.
Therefore continuous uploads cannot sustain uninterrupted playback in the
current app. Record `ASSET AV ... interrupted=1`, then repeat `ASSET PLAY
av_motion 100` after the upload finishes to capture short overlap windows.
Also run a clearly labeled supplemental **status + A/V, no uploads** row, using
row 2 traffic with the row 4 console commands, to measure sustained audio/LCD
impact. Do not record it as equivalent to full row 4. Changing player/upload
ownership is outside FR1. Existing synchronous playback also delays console
commands until the clip returns; start stress before PLAY.

Healthy RW DONE shape (all fields described above follow on the same line):

```text
FLASH STRESS DONE mode=rw passes=20 sectors=320 pass=20 sector=0 completed=6400 bytes=<n> verify_errors=0 xmem_errors=0 erase_count=6400 erase_avg_us=<n> erase_max_us=<n> write_count=<n> write_avg_us=<n> write_max_us=<n> read_count=<n> read_avg_us=<n> read_max_us=<n> chunk=256 gap_ms=0 elapsed_ms=<n> running=0 stopped=0 invalidated=1 crc32=<hex> wifi_up_before=1 wifi_up_after=1 ...
```

READ has `mode=read erase_count=0 write_count=0 invalidated=0`; the successful
start says `store=unchanged`. Verify/XMEM errors must be zero, and association
must survive. Record every other delta rather than assuming that data
correctness proves acceptable audio/HTTP latency. Stock mode should show
`secure_calls>0` under traffic; zero means the intended PSRAM HIF path was not
exercised. Before a destructive run save any wanted pack on the PC. The vendor
sectors are rated about 100k erase cycles; a 20-pass row (and this small matrix)
is negligible relative to that budget, but avoid unattended repeated matrices.

To restore the normal image and a valid store:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1
python -B tools/assetpack.py testpack build/fr1-restore.bin --exe build/host/Debug/assetpack.exe --short
# Rejoin as above after flashing, then:
python -B tools/packpush.py <IP> build/fr1-restore.bin
```

Issue `ASSET SAVE`, wait for reset and `ASSET SAVED ...`, then `ASSET FORGET`,
`RESET`, `ASSET LIST`, `ASSET PLAY v_motion`. Expect `src=store` and successful
playback. Normal boot has flags 0/1 and rejects FLASH STRESS. For an empty store,
use normal `ASSET ERASE` instead, then FORGET/RESET to select builtin.

## Board results (2026-11-20)

All of these runs were on board #2X, Wi-Fi joined at RSSI −39 dBm on channel 12, and used 2-pass RW runs (640 sector erase/program/verify cycles) unless a row says otherwise. Durations are `FLASH STRESS` call times measured with RTC TIME1U. The worker runs at priority 0, so call times include preemption by other tasks. With LVGL running, they are upper bounds.

**SDK correction:** in this SDK only **sector erase** masks interrupts (`XMEMWFF3.c:1321-1331`). The ordinary flash write branch doesn't (see the source table above).

### Default image (CPU-bounce HIF)

| Run | LVGL | Traffic | verify / xmem errors | Erase avg / max (ms) | 256 B write avg / max (ms) | Wi-Fi / HIF | Other |
|---|---|---|---|---|---|---|---|
| Control: radio never started | running | none | 0 / 0 | 30.0 / 57.8 | 1.90 / 30.8 | — | LVGL longest gap 69 ms, LCD SPI errors 0 |
| 1: joined, idle | running | none | 0 / 0 | 31.0 / 59.6 | 2.05 / 35.1 | up, 0 errors | — |
| 2: HTTP `/status` + ping | running | 381 polls | 0 / 0 | 30.8 / 56.3 | 2.02 / 33.0 | up, 0 errors | 9 HTTP timeouts and 16.7% ping loss. The same load with **no** stress gave 9 timeouts and 14.9% loss, so the stress made no difference |
| 3: pack uploads | running | 4.7 MB POST loop | 0 / 0 | 31.0 / 57.3 | 2.03 / 39.2 | up, 0 errors | The tool aborted every upload (its timeout bug, since fixed). The aborted uploads then hung the board (M1b) |
| 3u: 1 MB/s UDP + `/status` + ping | stuck (M1b) | 95 MB UDP | 0 / 0 | 26.0 / 45.9 | 0.54 / 3.2 | up, 0 errors | Board dropped 10,703 of about 54k UDP packets; 12 of 287 HTTP polls timed out; 21.7% ping loss |
| Audio: 25 s tone, 1 pass | paused | none | 0 / 0 | 26.1 / 37.8 | 0.54 / 2.3 | up, 0 errors | **0 underruns**; all 551,250 samples played |
| READ, 10 passes: 1 MB/s UDP + `/status` + ping | paused | 45 MB UDP | 0 / 0 | — | — | up, 0 errors | 6,720 × 4 KiB reads, avg 1.2 / max 20 ms; 295 of 296 polls answered; 2.4% ping loss |

### Stock SDK HIF (`CC35_WIFI_BOUNCE_CPU=0`)

The stock path was active: `secure_calls` rose by about 30k per 15 s of UDP.

| Run | LVGL | Traffic | verify / xmem errors | Erase avg / max (ms) | Write / read max (ms) | Wi-Fi / HIF | Other |
|---|---|---|---|---|---|---|---|
| 1 MB/s UDP + `/status` + ping | paused | 50 MB UDP | 0 / 0 | 27.2 / **280** (3 erases >200 ms) | 176 / 177 | up, 0 errors | All 235 polls answered, but HTTP latency averaged 112 ms (43 ms on the default image). Heap free 102 KB (147 KB on the default image) |
| Tone + UDP + stress | paused | UDP, mostly not delivered | 0 / 0 | 26.3 / 45.7 | 4.9 / 4.6 | up | The tone failed at 11.8 s: 183 underruns, then the I2S failure latch. Only 4 of those underruns fell inside the stress window |
| Tone + UDP, **no** stress, fresh boot | paused | 25 MB UDP | — | — | — | ping only | The console hung |

The stock path shows doom #1's contention:
- flash calls wait behind HIF jobs on the shared secure uDMA for up to 280 ms;
- audio and the console fail under load **with no flash activity at all**.

These runs were not decomposed further, because the product image uses the CPU bounce.

### Not run, and why

- **Uploads concurrent with stress, and A/V with stress (planned rows 3 and 4):** blocked by M1b at the time. Rerun after M1d below.
- **Gap and chunk rows (5a, 5b, 6):** there was no failure on the default path to mitigate. `gap_ms` remains available for spreading erases out.
- **UART overruns while typing during erases:** not exercised.

### M1d rerun of rows 3 and 4 (TX-only LCD DMA, 2026-11-20)

Image: `CC35_FLASH_RADIO_TEST=1`, TX-only LCD DMA, `LCD DMA PRIO lcd`, LVGL running, joined at RSSI -27 dBm. No `SYS RESET` between rows; 2-pass RW runs (640 cycles).

| Run | Traffic | verify / xmem errors | Erase avg / max (ms) | Wi-Fi / HIF | LCD | Other |
|---|---|---|---|---|---|---|
| 3: uploads + stress | 58 x 4.7 MB uploads at 675.7 KB/s, `/status`, ping | 0 / 0 | 94 / 2,623 (call time; the priority-0 worker is preempted by upload handling) | up, 0 disconnects, 0 errors | 0 timeouts, 0 cancels | 0% ping loss; 56 of 58 `/status` polls timed out (HTTP server busy with uploads, as in M1c) |
| 4s: A/V + stress, no uploads | `/status` + ping | 0 / 0 | 28.9 / **47.6** (all 640 in 20-50 ms) | up, 0 errors | 0 / 0 | **A/V failed at frame 1**: 4 underruns, 3 recoveries, audio latched `failed=1` (`RESET` needed); 53% ping loss, 52 of 432 polls timed out |
| Control: A/V, no stress | `/status` + ping | — | — | up | 0 / 0 | 1,500 frames, 0 late, 0 underruns, A/V offset 20-31 ms |

Row 4 with uploads was not run: uploads interrupt playback by design (row 4 limitation above).

**Result:** the LCD no longer limits anything here, and flash data stays correct with uploads running. The limit is audio: the worst erase (47.6 ms masked) is longer than the I2S ring (about 46 ms), so an erase that overlaps playback underruns it and trips the audio failure latch.

## Verdict and workaround (reviewer)

**The doom #7 rule is not confirmed.** Across about 4,800 sector erase/program/verify cycles (about 19.7 MB programmed) plus 6,720 sector reads, all with the radio up:
- there were zero data errors and zero driver errors;
- association never dropped, and HIF reported zero errors;
- this held on both HIF paths, under 1 MB/s receive load, HTTP polling and ping.

On the default image, traffic health during the stress matched the no-stress baseline.

**The real cost is interrupt-masked time per sector erase:** 26–31 ms on average and at most 46 ms with LVGL paused. With LVGL running, the measured call time reaches up to 60 ms, but that includes preemption.
- **Audio:** the I2S ring covers about 46 ms, so audio rode through a full pass.
- **LVGL:** frames stall for up to about 65 ms per erase.

**Workaround status:**
- Keep the CPU-bounce HIF, which is already the default.
- With the stock SDK path, flash calls stall for up to 280 ms behind Wi-Fi jobs, and audio and the console fail under load even without flash.
- Erase one sector at a time, and yield between sectors.
- Treat erases as a possible audio glitch during A/V: the worst masked time is at the ring's margin.
- Writes and reads are cheap: 0.5 ms per 256 B, 1.2 ms per 4 KiB read.

**Production policy (updated after M1d):**
1. The LCD DMA loss is fixed (M1d, TX-only), and uploads + stress pass.
2. A/V + stress fails: erases must not overlap audio playback.
3. Runtime `ASSET SAVE` and W1 credential writes without a reset are feasible **only while audio is idle**: refuse or defer the write while I2S runs, and don't start audio during a write. Until that guard exists, P2's boot-only window stays.

**Questions for TI:**
- Can the wireless core read the shared external flash at runtime, which would conflict with STIG erase?
- What is the datasheet worst-case sector erase time for the MX25U3235F? A long-tail erase beyond about 46 ms would underrun audio.

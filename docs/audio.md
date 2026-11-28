# A5 video with audio

Implemented and board-tested on board #2X (results below). Host timing and
generated clocks are not M33 or scope measurements.

## Wiring

Power down before wiring the owner's WeAct PCM5100A + class-D module.

| Module | GPIO | LaunchPad | Configuration |
|---|---:|---|---|
| BCK | 19 | BP.38 | I2S SCK |
| LRCK | 16 | BP.37 | I2S WS |
| DIN | 17 | BP.4 | SD1 output; SD0 disabled |
| MC / MCLK | GND | BP.22 | DAC BCK PLL; no MCU MCLK |
| SD | — | unconnected | Owner's existing amp configuration |
| VIN | — | **5 V, BP.21** | Reference module produced static at 3.3 V |
| GND | — | BP.22 | Common ground |

The optional EC11 **push is disabled** in this audio-enabled image. Disconnect
its switch from BP.4. Rotation remains opt-in on GPIO10/11; both LaunchPad
buttons and `INPUT CLICK` still work. GPIO0/BP.2 was deliberately not selected:
the current hardware document says it is NC by default and shares the slow-clock
pad. This is the spec's permitted drop-push alternative, with no board mod.

## Format and conversion

The unchanged `SPASSET1` magic has format version **2** when audio is included;
readers accept versions 1 and 2. A VIDEO `intro` has an optional AUDIO entry
`intro_audio`. Suffix linkage preserves the 80-byte manifest and existing
opaque HTTP/PSRAM/retention paths. Audio is optional and separately inspectable;
IDs with audio are limited to 25 characters. Opening rejects orphan audio or
different frame counts/FPS. Old video-only packs remain readable.

For AUDIO, width is sample rate (22050 or 44100), height is channels (1 or 2),
format is PCM16=4 or IMA16=5. FPS/frame count match the linked VIDEO exactly.
One ordinary 12-byte descriptor per video frame points to an independent audio
block. Sample-frame boundaries are `floor(n * rate * fps_den / fps_num)`;
adjacent boundary differences give block counts, with no accumulated rounding.
At 30 FPS: exactly 735 or 1470 sample frames/block. Audio FPS is 1..30;
the VIDEO limit of 5 s/150 frames remains. A sample frame contains all channels.

PCM uses codec RAW=2, signed little-endian interleaved PCM16. IMA uses codec
ADPCM=3: one 4-byte channel header (s16 first predictor, u8 step index 0..88,
u8 reserved zero), then standard IMA nibbles in sample-major/channel order,
low nibble first. The predictor is sample zero; every subsequent sample has
one nibble/channel. An unused final high nibble must be zero. Exact stored
lengths are `samples*channels*2` and `4*channels+ceil((samples-1)*channels/2)`.
No WAVE container, channel groups or cross-block predictor state are stored.
Entry and whole-pack CRCs cover tables, headers and payload; canonical bounds,
codecs, lengths, indices, padding and metadata are validated before playback.
The decoder streams directly into stereo DMA buffers and duplicates mono.
IMA is approximately 4:1, with small per-block header overhead. PCM is lossless.
PCM LZ4 is not implemented; PCM and IMA provide the required baseline/comparison.

```powershell
powershell -ExecutionPolicy Bypass -File scripts/check.ps1 -Clean
python -B tools/assetpack.py build build/clip.bin --video intro clip.mp4 --seconds 5 --fps 30 --audio-rate 22050 --audio-channels 1 --audio-codec adpcm
python -B tools/assetpack.py build build/muted.bin --video intro clip.mp4 --no-audio
python -B tools/assetpack.py testpack build/av.bin --av
build/host/Debug/assetpack.exe info build/av.bin
build/host/Debug/spi_sim.exe --pack build/av.bin --bench-play av_motion
build/host/Debug/spi_sim.exe --pack build/av.bin --play av_sync
```

An ordinary `--video` extracts the source audio when present. Audio resampling
and channel conversion happen in ffmpeg; output is padded or trimmed to the
actual encoded VIDEO sample count. A video-only source stays video-only.
Conversion uses worktree-local temporary output and replaces the destination
only after every entry validates. The lower-level encoder accepts `--type audio
--width <rate> --height <channels> --fps <fps> --codec pcm|adpcm`, PCM16 stdin,
and `--append` to an existing pack containing its VIDEO.

`testpack --av` generates `av_sync` (5 s/30 FPS, single white frame and 20 ms
1 kHz click at every integer second), `av_motion` (testsrc2 plus stereo chirps),
and `_cheap` copies at 22050 mono IMA. Default main clips are 44100 stereo PCM.
`--short` uses 0.2 s. For like-for-like encoding comparisons, main clips accept
`--audio-codec adpcm`, or `--audio-rate 22050 --audio-channels 1 --audio-codec pcm`.
Everything comes from local ffmpeg lavfi, without downloaded media.

## I2S and scheduling

I2SWFF3 uses true I2S, PCM16 memory, dual-phase stereo, 16 padding bits after
each word: 32-bit slots, **64 BCK/sample frame**. ADFS requests 11.2896 MHz
(generated integer 11,289,596 Hz); divisors 8/4 give approximately
22,049.992/44,099.984 Hz and BCK 1.4112/2.8224 MHz. DAC lock at 22.05 kHz
still needs listening. It uses **private I2S pointer DMA**, no host DMA channel;
LCD SPI stays TX/RX 0/1, UART 2/3, Wi-Fi 11 reserved.

Four 256-frame stereo transactions reserve **4096 bytes DMEM**, 23.22 ms at
44100 or 46.44 ms at 22050. Ring, transaction/control state, static TCB and
3072-byte stack share `.internalRAM.bss.audio`; generated I2SWFF3 mutable
state is explicitly linked to DMEM. No audio DMA reads PSRAM, flash or DTCM.
The priority-2 audio task decodes/copies from the borrowed validated pack,
above priority-1 console/video and LVGL. No allocations or UART formatting
occur in source callbacks or ISRs. Source replacement acknowledges only after
the task and DMA drain, before a pack writer can replace bytes.

Callbacks release only the predecessor of the SDK callback transaction;
that transaction itself can still be DMA-owned. Queues are finite so overdue
refill cannot race DMA. WS/bus/pointer errors, queue exhaustion and a 100 ms
no-completion watchdog notify the task. It masks I2S interrupts, drains for
up to 50 ms, then stops clocks/AIF before discarding PTR-NEXT if stuck.
It never enters SDK stopWrite's busy wait while pointers are busy. Retries
back off 50/100/200/400/800/1000 ms; two healthy seconds reset the back-off.
Recovery re-decodes from the last confirmed output position, so a glitch can
repeat up to one transaction; queued-but-unheard data is not silently skipped.
STOP cancels pending recovery. A/V progress uses confirmed DMA samples only,
with a five-second stall bound and a clip-duration-plus-three-seconds deadline.
Three recovery attempts without a new completion latch failure, stop retries,
and refuse later starts until device reset (A5c below).

### A5c completion watchdog and unrecoverable I2S (2026-11-18)

**Board evidence from the reviewer, A5b image:** a 20 s tone stops advancing
at about 48,000 samples during Wi-Fi join. STATUS reports `running=1
position=48640 underruns=38 recoveries=38 drain_timeouts=38
decode_max_us=59901`. No transfer completes thereafter. A later 44.1 kHz
`av_sync` start (including close/reopen after the 22.05 kHz tone) does not
revive it. The probe finds the console delayed in `av_player_play`'s `due < 0`
loop, audio waiting on its notification, and the CPU idle; HTTP/ping work.
This disproves the earlier attribution of this particular hang to SDK close.
The unsafe close path still exists in the SDK and remains guarded.

The livelock is proven: `audio_i2s_position` adds up to 256 speculative samples
while running and not faulted. Re-prime/fault transitions make that estimate
oscillate with **no completed DMA**. A5b's `position != last_position` refreshed
both video-wait and audio-tail watchdogs on each oscillation. A5c separates
presentation position from liveness with `audio_i2s_progress`, an atomic
snapshot of confirmed samples and the terminal failure latch. Only a strictly
increasing confirmed count refreshes progress, including inside the driver's
100 ms watchdog. The final audio tail waits for confirmed completion too.

Ranked candidates for the initial break / persistence (SDK paths under
`C:/ti/simplelink_wifi_sdk_10_20_00_39/source/`):

| Rank | Candidate | Evidence and remaining uncertainty |
|---|---|---|
| 1 | Join starvation causes pointer underflow; aborted I2S state cannot drain | CME priority 8 synchronously runs 4096 PBKDF2 iterations (`ti/net/wifi_stack/cme/cme_connection_mng.c:335-338,6616-6648`); HIF priority 7 also has busy/critical paths. This exceeds the 23/46 ms ring. `inc/hw_i2s.h:449-489` says late OUT-NEXT raises PTR_ERR and disables output; current OUTPTR is read-only. Every reviewer recovery times out. Underflow is a supported trigger mechanism; the exact wedged state needs a register capture. |
| 2 | SOC PLL / ADFS reference changes across radio start | Generated `I2SWFF3_hwAttrs` selects un-swallowed 80 MHz SOC_PLL, ADFS 11,289,596 Hz. `I2SWFF3.c:1070-1116` reselects/reprograms it on every start; `i2s.h:967-975` and `hw_i2s.h:1299-1351` describe CLKCFG. No explicit I2S/PLL write was found in the inspected host Wi-Fi bring-up. Radio firmware is opaque; a PLL transition is possible, not proven. A complete reopen failing to help weakens a mere lost configuration theory. |
| 3 | Power dependency / reset / DISALLOW_SLEEP imbalance | SDK startClocks sets and stopClocks releases the sleep constraint once each (`I2SWFF3.c:231-267`). Existing lifecycle paths are paired; A5c tracks `clocks_started` independently of `running` through drain, avoiding duplicate releases on cancel. `PowerWFF3.c:474-536` dependency release/acquire only writes CLKCFG=0/1; it does not reset I2S. Wi-Fi `plat/init_device.c:221,275` pairs its own sleep constraint; `wlan_irq_adapt.c:166-194` controls CONNSTP, not I2S reset. `cc35_idle_hook` itself only accounts idle time. Tickless `kernel/freertos/dpl/PowerWFF3_freertos.c:155-157` checks DISALLOW_SLEEP before deep sleep, using WFI-only idle when set. PC in idle does not prove deep sleep or a balance failure. |
| 4 | Pin remux | I2S GPIO16/17/19 are owned by the handle. Inspected Wi-Fi bring-up has no remux of these pins (legacy WLAN GPIO code is disabled). A reopen reclaims the same I2S pins. Least supported candidate. |

**Revival decision / documented limit:** there is no documented I2S peripheral
reset in driverlib `prcm.h`, `i2s.h`, PowerWFF3, or the device register headers.
`I2SResetWclkCounter` resets only the sample clock counter. Dependency cycling
does not power-cycle a peripheral domain; it gates CLKCFG, which is also done
by the reviewer's ineffective close/reopen. `I2S_stopClocks` already disables
AIF, stamp generator, controller clocks and ADFS; the following start
reinitializes them. None is documented to clear a wedged read-only OUTPTR.
There is therefore **no supported, verified software-only peripheral revival
path to implement from this evidence**. This is not a claim that silicon
revival is impossible. We do not write reserved reset bits or globally reset
the radio/PLL. The permitted failure fallback is used; see chip limit 7.

The audio task allows **three failed recovery attempts** after the original
fault, counting a failure when a re-primed run faults without any new completed
sample. A confirmed advance resets `failed_recoveries` to zero immediately;
two healthy seconds still reset the backoff. The attempts use 50/100/200 ms
backoff in the no-progress case, each followed by the 100 ms watchdog and at
most a 50 ms drain. At the third failure `failed=1`, `running=0`, retries stop,
and DMA/clocks drain/abort once. No background formatting occurs. The owner
reports `AUDIO ERROR` and `ASSET AV ... error=-5`; later starts refuse with
`AUDIO ERROR recovery exhausted; device RESET required`. A busy rate-change
guard also latches failure immediately with `AUDIO ERROR I2S pointers busy
after drain; device RESET required`. STOP releases the source but never clears
the failure latch. `AUDIO RESET` explicitly returns `AUDIO ERROR no supported
peripheral reset; device RESET required`; it is **not** a revival command.
The normal whole-device `RESET` command is the recovery option. This
implementer has not invoked it or accessed hardware.

Current waits and bounds (RTOS scheduling and working LCD/UART assumed):

| Wait/work | Bound |
|---|---|
| Video audio-clock wait and audio tail | 1 ms sleeps; 5000 ms since confirmed progress (`error=-2`), or ceil(clip samples/rate) + 3000 ms overall (`error=-4`), whichever expires first; failure latch returns `error=-5` immediately |
| Repeated play | One audio session for all loops (AV2): the source callback wraps the clip, so the stream never stops at a loop boundary; the deadline is loops x duration + (loops - 1) x 3000 ms + 3000 ms; console accepts 1..1000 loops; first error ends all loops |
| Start / stop acknowledgement | 250 ms each, including cancellation on timeout; old token discard is nonblocking; final stop may add 250 ms to the playback deadline |
| Drain | 50 ms; SDK stopWrite/close only entered after required pointer reads are all zero, with I2S interrupts masked and no producer |
| Retry | 50/100/200/400/800/1000 ms scheduled backoff; at most three consecutive unsuccessful attempts; no blocking pointer wait |
| Audio worker notification | 1 ms |
| Prime/refill | Four 256-frame source calls maximum per service; recovery seek visits at most 150 frame boundaries and discards at most one frame's audio in chunks of 32; zero-length read now returns silence instead of looping |

Deadlines cannot preempt masked interrupts/higher-priority SDK work or a
nonreturning LCD/console callback. Existing `st7789_wait` uses an unbounded
SPI completion semaphore and the shared UART/mutex output path is unchanged.
These are separate transport-failure risks, outside the audio livelock fix;
the new bounds are not a general LCD/UART hang guarantee.

STATUS keeps its first line and adds a second line: `completed` is raw confirmed
sample frames (multiples of 256, possibly padded beyond clip length),
`failed_recoveries`, `failed`, raw `out_current` (AIFOUTPTR +0x2c), `out_next`
(AIFOPTNXT +0x28), `clkcfg` (+0x1000), `dma_config` (AIFDMACFG +0x04), unmasked
`irq`, `wclk`, `sleep_owned` (our startClocks/stopClocks balance, 0 or 1), global
`sleep_constraints` and I2S `dependency` count. Normally a stream has
sleep_owned=1 and sleep_constraints>=1; stopped has sleep_owned=0. A retained
handle normally has dependency=1. Wi-Fi/other drivers may own other sleep
constraints. Clock/IRQ fields are live snapshots, **not a first-fault capture**;
stopClocks clears IRQ flags, so a later irq=0 does not rule out underflow.

Host validation includes the production watchdog with oscillating interpolation,
frozen completions, absolute deadline despite slow progress, backwards counts,
millisecond wrap, terminal failure and short tail deadlines. The real audio
service fake covers three no-completion retries, reset of the failure streak
on completion, refusal after latch, all four busy close-pointer guards, paired
clock ownership, cancellation and diagnostics.

A5c offline validation:

- `powershell -ExecutionPolicy Bypass -File scripts/check.ps1 -Clean` stops
  during existing host-build cleanup with `CHECK error: Access to the path is
  denied`. The denied operation was not retried through another command;
  no fresh main simulator/asset-suite pass is claimed.
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-fw-host.ps1`
  passes **6/6 Win32 Debug CTests** with `/W4 /WX`: existing four helpers,
  real I2S service/callback tests, and the production A/V completion watchdog.
  The final run includes duplicate/stale completion rejection as well as
  frozen completion/interpolation oscillation and the failure limit.
- `scripts/build-fw.ps1 -Clean` (Wi-Fi) and `scripts/build-fw.ps1 -Clean
  -MakeVariables CC35_WIFI=0` compile with **0 compiler warnings**, then fail
  at the pre-existing `.incbin` error: `Could not find incbin file` for the
  regular 62,358-byte `build/assets-short.bin`. Logs are preserved in
  `build/a5c-wifi1-build.log` and `build/a5c-wifi0-build.log`. The final
  monotonic-completion audio object was also rebuilt successfully through its
  normal Wi-Fi make target. No change to that unrelated embedding issue.
- Neither link/sign nor the placement audits run. There is **no A5c image
  size, final map or region delta** to report. TI object inspection shows
  `.internalRAM.bss.audio` **8072 B**, A5b 8016 B, **+56 B** (120 B below the
  8192 B input audit ceiling). A/V static report remains 640 B; the DMA ring
  and audio stack remain 4096/3072 B. Evidence:
  `build/a5c-audio-sections.txt`; [memory-map.md](memory-map.md) retains its
  baseline tables with an explicit A5c object-only note.
- `git diff --check` passes. No hardware, network, secrets, git writes,
  executable copies/renames, or writes outside this worktree were used.

### A5b lifecycle fix (2026-11-18; board acceptance pending)

Historical A5b design/results below; A5c above supersedes its progress test,
unlimited recovery and same-rate retry advice. The A5b board acceptance failed.

The A5 recovery DMA barrier did not make SDK close safe. In SDK 10.20.00.39,
`I2SWFF3.c:167-169` waits without a deadline for **all four** input/output
current/next pointers. `I2S_stopWrite` has the same output-only waits at
lines 367-368. Driverlib `i2s.h:397-420` requires draining before disabling
AIF and then its clocks. `I2SStop` only writes zero to `AIFDMACFG` (offset
0x04). `I2SSetOutPointer(0)` writes `AIFOPTNXT` (0x28), while `AIFOUTPTR`
(0x2c) is read-only (`inc/hw_i2s.h:449-489`). Neither operation proves the
current pointer zero after a forced drain. This is a concrete path to the
console-only hang seen below; no register snapshot was taken on the board.
The old host fake incorrectly cleared current in `stopClocks`, hiding it.

Chosen design: **option (a), retain the handle across plays**. Same-rate plays
use the existing bounded drain and queue/AIF reinitialization used by recovery.
`I2S_startClocks` calls `initHw` and `enableClocks`; the latter writes
`AIFDMACFG` through `I2SStart`. No claim is made that this clears read-only
pointers. Only a rate change closes/reopens, and only after all four pointer
reads are zero with AIF and its interrupts stopped. A rate change with any
stuck pointer prints `AUDIO ERROR rate change: I2S pointers busy; retry current
rate` and A/V returns `error=-1` / `ASSET ERROR`. The old handle stays usable
for a same-rate retry. If the hardware remains faulty, retries may glitch or
fail cleanly; no unchecked close or full-chip reset is attempted. There is no
documented I2S peripheral-reset API in this SDK's driverlib/PRCM headers
(the WCLK counter reset is not a peripheral reset). Pin/power dependency
ownership stays with the retained handle; stopped streams release the sleep
constraint and disable AIF/controller clocks/ADFS.

Lifecycle waits and work bounds:

| Operation | Bound / outcome |
|---|---|
| Start acknowledgement | 250 ms; `AUDIO ERROR start ack timeout (250 ms)`, return -1 |
| Stop acknowledgement | 250 ms; `AUDIO ERROR stop ack timeout (250 ms)`, return -1; A/V reports error=-3 |
| Drain | 50 ms, checked once per task service; then stop AIF/clocks and discard NEXT |
| Old acknowledgement discard | Semaphore take with 0 ticks |
| Worker sleep | Notification take with 1 ms timeout |
| Refill / prime | At most four 256-frame source calls per service / start |
| Recovery | 50/100/200/400/800/1000 ms back-off, no blocking pointer wait |
| A/V progress | 5000 ms without position progress; 1 ms scheduler sleeps |
| SDK stopWrite / close pointer loops | Entered only with their pointers already zero, interrupts masked and no producer |

These are RTOS tick deadlines; higher-priority work or masked interrupts can
delay task scheduling past a deadline. Existing shared console UART/mutex I/O
is unchanged. Diagnostics use that normal console path only in the console
owner, never in the audio task/ISR. On an acknowledgement timeout, the owner
cancels the pending request and recovery, masks I2S, stops DMA if active and
clears source/context before returning. This source-lifetime barrier relies
on the documented one priority-1 owner and nonblocking priority-2 source
callbacks on the single-core M33: the owner cannot run inside a callback.
Late semaphore tokens are discarded before a new request. `timeouts` and
`drain_timeouts` in `AUDIO STATUS` are cumulative since boot, including across
explicit starts; existing decode/underrun/recovery counters remain per play.
Finite streams stop from confirmed completion, including a padded last block;
they do not stop from a speculative queued/interpolated position.

Wi-Fi join analysis (SDK paths relative to `source/` unless stated):

| Task | FreeRTOS priority | Evidence |
|---|---:|---|
| Console / video, Wi-Fi command worker, LVGL, HTTP | 1 | application `xTaskCreate` calls |
| Audio | 2 | `audio_i2s_start` |
| RTOS timer service | 5 | generated `FreeRTOSConfig.h` |
| HIF transport | 7 | `ti/net/wifi_stack/app_entry/init_host.h:136`, `init_host.c:129`, driver `trnspt_thread.c:368` |
| TCP/IP | 7 | `third_party/lwip/ti_config/lwip-port/osi/include/lwipopts.h:517` |
| CME / supplicant | 8 | `ti/net/wifi_stack/cme/cme_defs.h:255`, `cme.c:5427` |
| Event transport | 8 | `inc_common/control_cmd_fw.h:52`, `fw_control_cmd/control_cmd_fw.c:1929` |

`osi_dpl.c:osi_ThreadCreate` passes the priority directly to TaskP. Higher
numbers preempt lower ones; this image has 10 priorities. The priority-1
application join worker alone cannot starve audio. SDK
`cme/cme_connection_mng.c:5499,6616-6648` calls synchronous
`pbkdf2_sha1(..., 4096, ...)` for passphrase PMK derivation. The comment at
335-338 explicitly warns it takes seconds and starves lower-priority tasks;
its proposed PMK scheduling instrumentation remains disabled with `#if 0`.
This explains a mechanism for audio refill starvation during join. HIF also
busy-waits for FIFO/DMA readiness (`wifi_platform/cc35xx/plat/hif.c`), and
`osi_EnterCritical` masks interrupts and disables scheduling. The existing CPU
PSRAM bounce avoids the known secure-XMEM DMA flush issue, but does not remove
all SDK critical sections. Offline code inspection cannot attribute each of
the 29 observed >100 ms gaps to PMK versus HIF/interrupt masking.

Priorities and the 100 ms watchdog are deliberately unchanged: raising audio
above CME would also put it above HIF, and a larger watchdog cannot refill a
23/46 ms DMA ring. Without board latency evidence neither is a verified safe
fix. Audio during Wi-Fi join may glitch/recover; it must never spin in SDK
close, and subsequent commands must return success or an explicit error.
Join first for uninterrupted playback. See chip-limits entries 5 and 6.

The 640-byte A/V report and the 512-byte enclosing video report now live in
static `.internalRAM.bss.assets`, owned by the sole console caller. AUDIO's
384-byte status report also moves to static DMEM. The console stack remains
4096 B. Expected `MEM console_stack_free_min` after the same plays is roughly
**1952/4096 B** (800 + 1152 B), subject to compiler frame layout and other
console paths. This is an estimate; only the reviewer can measure high-water.
The boot banner now says `SPI SCREEN build=<git hash> <date> <time>`.

A5b validation in this restricted run:

- `scripts/check.ps1 -Clean` was attempted and stopped with `CHECK error:
  Access to the path is denied` during the existing host build clean-up.
  That denied operation was not retried through another command. The main
  simulator/asset suite therefore has no fresh result in this run.
- The I2S service fake is now part of the standalone `tests/fw` CTest project,
  still invoked by `check.ps1`. `scripts/test-fw-host.ps1` passes **5/5** with
  MSVC Win32 `/W4 /WX`: the four existing helpers plus the expanded real audio
  service test. Coverage includes persistent current pointers, all four close
  guards, same-rate reuse/rate-change refusal, partial-block tone completion,
  stop mid-tone, missing start/stop worker, lost start ack after priming, stale
  tokens, cancellation/source lifetime, retry deadlines and wrap/watchdog.
- Both `scripts/build-fw.ps1 -Clean` and `scripts/build-fw.ps1 -Clean
  -MakeVariables CC35_WIFI=0` compiled project/SDK sources with **0 compiler
  warnings**, then failed at `.incbin` with `Could not find incbin file` for
  the existing regular 62,358-byte `build/assets-short.bin`. The pre-change
  offline baseline attempt had the same error. Logs are preserved at
  `build/a5b-wifi{0,1}-build.log`. No linker/signing/audit success or new
  firmware image is claimed; `build/fw` is the incomplete offline build.
- Baseline signed Wi-Fi image was 1,698,056 B. A5b final signed size and region
  deltas are unavailable because linking did not run. TI object inspection
  confirms +1,552 B of named DMEM inputs: +400 audio (8,016 B, below the 8,192 B
  ceiling), +512 enclosing video report, +640 A/V report. Final region padding
  and placement still require the audits. See [memory-map.md](memory-map.md).
- `git diff --check` passes. No board, network, secrets, git writes, executable
  copy/rename or writes outside the worktree were used.

Audio is master: shared `asset_av` math waits until frame n's sample deadline.
If at least two frame periods behind, skip directly to the latest due frame;
if only one period behind, render the late frame. Skipped frames are counted.
Every band of a skipped-to frame resolves back through SKIPs to its latest
independent payload. Sequential playback still avoids unchanged bands. This
preserves pixels without replaying all dropped frames or a target framebuffer.
Two existing DTCM LCD bands alternate on **sent** bands, not band number;
SPI is drained before reusing a buffer. Audio never waits for video or SPI.

Firmware output position is the last safely completed transaction plus tick
interpolation capped at 256 samples. It is conservative, approximately one
transaction plus 1 ms uncertain, not a queued-byte count or a wall-clock master.
It can step backwards during recovery and is never a progress signal. A/V offset is `(audio_samples - frame_deadline)
* 1000/rate` at the **final SPI drain**, positive meaning video late. This
software present is not an ST7789 scanout timestamp or measured DAC latency.
Windows uses waveOut's device sample position and a separate refill thread;
window playback ends after one A/V clip. Headless runs open no sound device:
they use the same scheduler with simulated audio position, host decode and
ideal-overlap 4.48 MB/s wire time. Neither simulator path measures M33 cost.

## Commands and reviewer board procedure

`AUDIO STATUS` snapshots rate, position, running, underruns, minimum queued
transactions, errors, recoveries, cumulative timeouts/drain_timeouts and maximum
refill decode us, followed by the completion/failure/register/power line documented
under A5c. `AUDIO TONE
<hz> <ms>` uses a quiet triangle at 22050 Hz (1..60000 ms, Hz below 11025),
then stops itself (`running=0`); `AUDIO STOP` also stops mid-tone. `ASSET PLAY <id> [loops]`
automatically finds audio in the selected flash/PSRAM/P1-restored pack.
It prints `ASSET AV` with presented/late/dropped, underruns, min_ring,
offset min/avg/max ms, video decode avg/max us, audio decode us per presented
video frame, refill maximum, I2S errors/recoveries and scheduler-tick idle %.
Audio decode includes priming and final silent/padded queued samples. Counters
are printed after play, never once per frame. Upload preemption stops/drains
both outputs at a frame boundary; status polling leaves playback running.

Owner/reviewer only, after wiring/reviewing/flashing the image:

1. At COM17 115200 8N1 send `AUDIO TONE 1000 1000`, wait 2 s, then
   `AUDIO STATUS`. Hear a 1 s tone; expect rate=22050, position=22050,
   running=0, underruns=0, errors=0, recoveries=0, timeouts=0.
2. Generate the full pack above. On the already joined board's IP, run
   `python -B tools/packpush.py <IP> build/av.bin`. Expect upload CRC success,
   8 validated entries and source PSRAM. This implementer uses no network.
3. Send `ASSET PLAY av_sync`. Expect 150 presented frames, underruns=0,
   i2s_errors=0, recoveries=0, no drops; offset within one 33.33 ms frame
   under normal load. Confirm each flash and click coincide by eye/ear.
4. Send `ASSET PLAY av_motion`, then `ASSET PLAY av_motion_cheap`, and
   `ASSET PLAY av_sync_cheap`. Record every printed field and listening result.
5. In a second terminal run `python -B tools/packpush.py <IP> --polls 600
   --interval 0.01` while repeating step 3–4. Do not include a pack argument:
   uploading replaces/interrupts playback, whereas polling tests contention.
6. Send `RESET`, expect `ASSET RESTORED`, then repeat. For flash input build
   a **short** A/V pack and embed with `-MakeVariables ASSET_PACK=build/av-short.bin`;
   `ASSET SRC flash`, then repeat. The full pack is an upload fixture, not an
   embedded-image budget promise. Do not change P2's flash store/layout here.

A5c regression sequence, reviewer only (not run by this implementer):

1. Repeat the 1 s tone check above. Also send `AUDIO TONE 1000 20000`, then
   `AUDIO STOP` mid-tone: expect `AUDIO stopped` and `AUDIO STATUS running=0`.
2. Start `AUDIO TONE 1000 20000`. Release COM17 from the console and run
   `python -B tools/wifi.py --port COM17 join` using the reviewer's existing
   credentials configuration. Expect `WIFI UP` and tool success. Reopen the
   console, send `AUDIO STATUS`, then `ASSET PLAY av_sync`. Expect an `ASSET AV`
   summary and the console prompt to return within **about 8.5 s** for one 5 s
   clip (8 s deadline, up to 250 ms stop, frame/output overhead; normal
   scheduling/LCD/UART assumed). Recovery counts during join may be
   nonzero. A frozen stream ends with `error=-5` (failed recovery), `error=-2`
   (5 s without confirmed progress), or `error=-4` (8 s total). A previously
   latched failure or busy rate-change guard returns `AUDIO ERROR ... device
   RESET required`, `ASSET AV ... error=-1` and `ASSET ERROR` promptly.
   Record both STATUS lines before and after play. In the reproduced wedged
   case expect failed=1, running=0, failed_recoveries=3 (or an immediate busy
   rate-change latch), and a frozen completed count. No endless retries.
3. Send `AUDIO RESET`: expect `AUDIO ERROR no supported peripheral reset;
   device RESET required`. Send `AUDIO TONE 1000 1000` while failed=1:
   expect refusal, no hang. Send the whole-device `RESET`, wait for boot and
   `ASSET RESTORED`, **join Wi-Fi before starting audio**, then send
   `AUDIO TONE 1000 1000`. After 2 s send `AUDIO STATUS`: hear the tone and
   expect position=22050, running=0, failed=0, underruns=0, sleep_owned=0.
4. With Wi-Fi joined after reset, run `ASSET PLAY av_sync`,
   `ASSET PLAY av_motion`, `ASSET PLAY av_sync_cheap`,
   `ASSET PLAY av_motion_cheap`. Compare with the A5 board table below:
   150 presented, late=0, dropped=0, underruns=0, min_ring=3,
   i2s_errors=0, recoveries=0, error=0; offsets within one 33.33 ms frame
   (idle reference min/avg/max: sync 0/2/26, motion 21/24/27,
   cheap sync 0/2/26, cheap motion 21/24/28 ms).
5. Repeat the four clips with HTTP polling as described above, then send `MEM`.
   Record `console_stack_free_min=<measured>/4096`; expected
   roughly 1888 B after the additional A5c snapshots/watchdog (A5b estimated
   1952 B), increased from the prior 800 B. Record the actual value,
   not the estimate, along with all AUDIO/ASSET AV fields.

## Results

2026-11-18, MSVC 19.51 Win32 Debug, local ffmpeg, five seconds/150 frames.
Bytes include each entry's block table, exclude the 32-byte pack header and
80-byte manifest records. Audio size is content-independent for these codecs.

| Clip | Video bytes | 44100 stereo PCM audio / A+V | 44100 stereo IMA audio / A+V | 22050 mono PCM audio / A+V | 22050 mono IMA audio / A+V |
|---|---:|---:|---:|---:|---:|
| av_sync | 19,720 | 883,800 / 903,520 | 223,350 / 243,070 | 222,300 / 242,020 | 57,450 / 77,170 |
| av_motion | 1,387,790 | 883,800 / 2,271,590 | 223,350 / 1,611,140 | 222,300 / 1,610,090 | 57,450 / 1,445,240 |

Default `av.bin` (both 44100 stereo PCM clips and both mono IMA cheap clips):
**4,698,192 B**, eight entries, 58.31% of Wi-Fi's 8,056,768-byte pack region.
`av-adpcm.bin` with main clips also IMA: 3,377,292 B. Main clips changed to
22050 mono PCM: 3,375,192 B. Short default A/V pack: **189,444 B**.
IMA round-trip unit fixtures (0.1 s sine, 12000 peak, both rates/channels)
have max error <=505 and RMS <=210.44 sample units; PCM is bit exact.
This bounds those fixtures, not arbitrary ADPCM signal quality.

One set of host bench runs (`build/a5-bench-*.txt`), audio decode us per video
frame. Times include streaming API/chunk overhead and exclude device output:

| Clip | 44100 stereo PCM | 44100 stereo IMA | 22050 mono PCM | 22050 mono IMA |
|---|---:|---:|---:|---:|
| av_sync audio avg / max us | 15.82 / 19.80 | 32.48 / 49.90 | 6.02 / 20.30 | 10.36 / 20.10 |
| av_motion audio avg / max us | 19.07 / 26.90 | 87.73 / 120.20 | 6.95 / 8.90 | 18.82 / 30.00 |

Video decode averages in the default pack: sync 22.82 us/frame, motion
324.79 us/frame; cheap copies 22.94/330.22. SKIP avoids 93.33%/15.25% of bands.
All simulated runs present 150 frames with late=0, dropped=0. Default motion
simulated offset is **21.836 / 23.747 / 25.714 ms** min/avg/max; sync is
0 / 1.714 / 25.714 ms. These offsets include an ideal SPI wire model and
host CPU times; they are **not measured device A/V sync or practical M33 FPS**.

Clean host check: **23/23 main CTests + 4/4 firmware helpers passed**, with
`/W4 /WX`. New tests cover both rates/channels/codecs, bounded error plus an
independent IMA golden vector, streaming/seek/EOF, exact and rational sample
math, scheduler wait/late/drop/offset accounting, SKIP resolution, re-signed
malformed audio metadata/tables/headers/padding, CRC/truncation, lavfi and
source-track extraction/resampling/padding/opt-out. The real I2S service runs
against deterministic RTOS/peripheral substitutes to check delayed safe-buffer
ownership, source positions, priority, WS errors, stuck-pointer drain deadline,
retry boundaries/cap, healthy reset, tick wrap, watchdog and stop cancellation.
No Windows listening or board test is claimed.

Firmware validation uses the normal scripts (build/sign/audit only):

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -Clean
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -Clean -MakeVariables CC35_WIFI=0
powershell -ExecutionPolicy Bypass -File scripts/memmap.ps1 -Variant a5-wifi0
```

Both configurations keep the existing built-in video-only fixtures for direct
comparison. The code discovers audio at play time in any validated pack; the
short v2 A/V fixture also passes the existing `.incbin` generator. Wi-Fi uses
the 62,358-byte short legacy pack, offline uses the 1,464,598-byte full legacy
pack. A short A/V flash build uses the explicit override in step 6 above.
DMA and channel audits cover the 4096-byte ring, 3072-byte audio stack, total
audio section <=8192 bytes, generated I2SWFF3 state in DMEM, I2S pins and SD0
disable, host DMA channels exactly 0..3, retained ranges and signed slot fit.

The baseline is the committed pre-A5 `docs/memory-map.md` table (same packs,
toolchain and configuration); after values come from this task's clean maps.

| Offline (CC35_WIFI=0) | Before bytes | A5 bytes | Delta |
|---|---:|---:|---:|
| FLASH region used | 1,934,032 | 1,948,560 | +14,528 |
| DMEM used | 256,416 | 264,192 | +7,776 |
| DTCM used | 54,540 | 54,540 | 0 |
| CRAM used | 14,072 | 14,072 | 0 |
| PSRAM reserved | 8,388,608 | 8,388,608 | 0 |

Offline signed image: **1,955,260 B**, slot headroom **1,161,796 B**.
DMEM free is 256,592 B, DTCM free 10,995 B. The audio section is 7,616 B;
the remaining RAM delta is generated/driver state and alignment. This does
not measure runtime stack high-water or free RTOS heap.

| Wi-Fi (CC35_WIFI=1) | Before bytes | A5 bytes | Delta |
|---|---:|---:|---:|
| FLASH region used | 1,679,028 | 1,687,280 | +8,252 |
| DMEM used | 465,789 | 473,557 | +7,768 |
| DTCM used | 50,637 | 50,637 | 0 |
| CRAM used | 14,072 | 14,072 | 0 |
| PSRAM reserved | 8,388,608 | 8,388,608 | 0 |

Wi-Fi DMEM free is **47,227 B**, DTCM free **14,898 B**. The same 7,616-byte
audio section fits both variants. The 8-byte difference in total RAM delta
between builds comes from generated state/alignment. Full subsystem reports
for both final variants are in [memory-map.md](memory-map.md); preserved
offline evidence is `build/a5-wifi0.map` and `build/a5-wifi0-memory.json`.
Wi-Fi signed image: **1,693,980 B**, slot headroom **1,423,076 B**. Both clean
firmware builds sign and pass the extended audit with **0 project and 0
SDK/generated compiler warnings**. Final `build/fw` is Wi-Fi=1 with the legacy
short built-in pack; this task did not access hardware, network or secrets.

## Board results (2026-11-18, board #2X, Wi-Fi image `5855be4`, WeAct PCM5100A)

Pack `build/av.bin` (4,698,192 B) pushed over Wi-Fi at 654 KB/s, then restored by
P1 after a reset (`src=psram restored=1`). The built-in flash pack has no audio
clips, so the flash-source row is not applicable.

| Source/load | Clip/rate/codec | Underruns/min_ring | Offset min/avg/max ms | Late/drop | Video decode avg/max us, audio us/frame | I2S errors/recoveries | Idle % |
|---|---|---|---|---|---|---|---|
| P1 restore / idle | av_sync 44.1k stereo PCM | 0/3 | 0/2/26 | 0/0 | 591/9077, 1467 | 0/0 | 93 |
| P1 restore / idle | av_motion 44.1k stereo PCM | 0/3 | 21/24/27 | 0/0 | 11239/13543, 1534 | 0/0 | 60 |
| P1 restore / idle | av_sync_cheap 22.05k mono ADPCM | 0/3 | 0/2/26 | 0/0 | 597/10033, 1013 | 0/0 | 93 |
| P1 restore / idle | av_motion_cheap 22.05k mono ADPCM | 0/3 | 21/24/28 | 0/0 | 11077/13675, 1046 | 0/0 | 62 |
| PSRAM / HTTP polls | av_sync | 0/3 | 0/2/28 | 0/0 | 738/14577, 1778 | 0/0 | 81 |
| PSRAM / HTTP polls | av_motion | 0/3 | 21/24/27 | 0/0 | 11311/13377, 1543 | 0/0 | 60 |
| PSRAM / HTTP polls | av_sync_cheap | 0/3 | 0/2/26 | 0/0 | 585/9229, 1007 | 0/0 | 94 |
| PSRAM / HTTP polls | av_motion_cheap | 0/3 | 21/24/28 | 0/0 | 11118/13082, 1061 | 0/0 | 61 |

- `AUDIO TONE 1000 2000`: tone heard, position 44100, 0 underruns, 0 errors.
- Listening: the owner saw the white flash with each of the 5 clicks of `av_sync`.
- Repeated plays (play, play; tone, stop, play) work.
- The ADPCM audio track is 57 KB per 5 s against 884 KB for 44.1k stereo PCM, at
  about two thirds of the per-frame audio cost.
- **Original bug; A5b retest failed, A5c acceptance pending:** `AUDIO TONE` left running while Wi-Fi joins gives 29 underruns and
  29 recoveries (stalls of more than 100 ms during the join). The next
  `ASSET PLAY` with audio then hangs the console for good (HTTP and ping still
  work). A5b still hangs: the reviewer measured 38 recoveries/drain timeouts
  with frozen completions and found the console delayed in the A/V due loop.
  The A5c analysis above corrects the root cause of this hang and bounds it;
  the initial I2S break across join still needs register evidence. A5c refuses
  a persistently failed peripheral until device RESET. No software peripheral
  reset or new successful board recovery/listening result is claimed.
- The HTTP server times out one connection after about 300 status polls at
  10 ms intervals, with or without playback (`rx_failed` rises, `lwip_min`
  drops to 1.3 KB), then recovers. This predates A5; it is a W1 topic.
- The console stack's minimum free space is 800/4096 B after A/V playback.

Open risks: DAC PLL lock at 22.05 kHz; I2S/SPI/Wi-Fi bus and interrupt contention;
combined audio/video PSRAM reads; acoustic/scanout latency beyond the software
offset estimate. Hardware acceptance is required before claiming practical A/V.

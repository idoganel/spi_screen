# M1b: LCD completion watchdog

Implemented offline, 2026-11-20. The upload-triggered loss of completion is
still unexplained. No board, probe, serial port or network was accessed.

## SDK investigation

Paths below are relative to `C:/ti/simplelink_wifi_sdk_10_20_00_39/`.

| Evidence | Finding |
|---|---|
| `source/ti/drivers/spi/SPIWFF3DMA.c:346-360` | Enables SPI DMA requests, then starts RX and TX using the channels in the handle's **HWAttrs**, not fixed application channel constants. |
| `source/ti/drivers/spi/SPIWFF3DMA.c:350-360`; `source/ti/devices/cc35xx/driverlib/dma.h:244-258` | SPI passes `remainingBytesBurst=true` even though driverlib documents that option as HIF-only and warns that an absent block request prevents completion. With LCD block size=1 and whole-word jobs, the documented short-block case should not arise. This discrepancy is a hypothesis to investigate with TCTL/JCTL/TSTA, not a demonstrated cause or a reason to change the successful transport speculatively. |
| `source/ti/drivers/spi/SPIWFF3DMA.c:375-504` | Completion needs RX remaining=0 **and** SPI DMARX. The final branch clears both request enables before posting the callback SWI. A transfer with remaining bytes and no DMARX never reaches that callback. |
| `source/ti/drivers/spi/SPIWFF3DMA.c:838-1013` | SDK cancel holds interrupts masked, aborts TX, spins on BUSY, aborts RX, clears this handle's interrupts, reinitializes hardware and moves the canceled job to the SWI completion list. |
| `source/ti/drivers/dma/DMAWFF3.c:52-62` | Channel abort spins on RUN without a software bound, despite the comment promising completion within eight clocks. Calling stock cancel would reintroduce an indefinite wait. |
| `source/ti/drivers/spi/SPIWFF3DMA.c:1182-1190` | `flushFifos(hwAttrs)` disables the requested IP but resets **SPI0**, including its unbounded reset poll, even for SPI1. This is a proven SDK recovery hazard, not proof of the upload hang's cause. |
| `source/ti/drivers/spi/SPIWFF3DMA.c:651-683,1378-1382` | SWI detaches completed jobs and releases one DISALLOW_SLEEP constraint per job before invoking its callback. The bounded local cancel preserves this ownership/accounting. FreeRTOS SwiP runs in an interrupt (`kernel/freertos/dpl/SwiP_freertos.c:160`), so it cannot be half-executed concurrently with the task under the IRQ mask. |
| `source/ti/drivers/dma/DMAWFF3.c:83-130` | One-time initialization disables/clears all DMA interrupts and disconnects all channels. Normal LCD starts do not run this again. |
| `source/ti/devices/cc35xx/driverlib/dma.c:59-88,97-113,122-164` | Channel-select updates are read/modify/write on shared CHCTL0/1. Job configuration/start writes are channel-local. LCD 0/1 use CHCTL0; HIF 11 uses CHCTL1, so their mux writes do not share a register. No global job reset occurs here. |
| `source/ti/devices/cc35xx/driverlib/dma.h:392` | The unmasked `DMAIntStatus(false)` branch reads write-only DMASICLR instead of DMASRIS. The snapshot reads the named raw-status registers directly, avoiding this diagnostic helper defect. |
| `source/ti/drivers/net/wifi/wifi_platform/cc35xx/plat/bus_hif.c:37,50,96,136,189` | HIF uses channel 11, initialized once and passed into the read/write functions. It does not allocate an LCD channel. |
| `source/ti/drivers/net/wifi/wifi_platform/cc35xx/plat/hif.c:43-45,176-189,354-370,496-513` | HIF configures its own channel with four 32-bit words per arbitration block; LCD uses one word. HIF spins on its channel's completion and asserts on abort/exception. No active global priority write, global disable, or clear-all recovery was found in these paths. The priority write at line 188 is commented out. |

The existing CPU bounce in `wifi_xmem.c` avoids the separate host-XIP secure
uDMA path, as in doom chip-limits #1. It does not remove host-DMA contention
with HIF channel 11. The audit still reserves LCD 0/1, UART 2/3 and HIF 11
(doom chip-limits #6).

F4 polled commands already check DMACR=0, mask the SPI interrupts, drain RX,
wait for TFE and !BUSY before DC edges, and clear flags before restoring the
mask. SDK `SPI_transfer` also clears SPI flags at lines 800-808. Contrary to a
possible reading of its helper name, the SDK does **not** reliably flush SPI1
RX between transfers: its FIFO reset is hard-coded to SPI0. Our F4 RX drain
therefore remains necessary. No demonstrated stale-RX/DMACR defect was found
in F4, and its successful command path is unchanged.

## Recovery contract

Each <=16,382-byte pixel job waits at most
`max(20, ceil(bytes * 32000 / actual_hz))` milliseconds, rounded up to RTOS
ticks with an extra partial-tick allowance. At 40 MHz the bound is 20 ms
(22 ticks with this 1 ms kernel); at 100 kHz the largest job is 5,243 ms plus
that allowance. This is the bound of each semaphore wait; elapsed time in the
snapshot starts at job submission, so it includes rendering/preemption before
the caller enters `st7789_wait`. Scheduler starvation or globally masked IRQs
can extend wall time beyond a software timeout.
The watchdog cannot run inside a stalled SDK HWI or while another component
keeps interrupts masked. In particular the SDK's existing RX-overflow ISR
still uses its stock cancel internally. The observed CPU-idle, missing-DMA
completion state is covered by this task-context watchdog.

On deadline expiry, a zero-time semaphore recheck under the IRQ mask closes
the completion race. Before any register write, the owner saves job metadata,
all 28 registers below and all 15 HIF statistics. Hardware can advance while
being sampled; this is a sequential register sample, not a bus-atomic capture.

The bounded equivalent of SDK cancel is intentionally restricted to the one
callback-mode job this driver owns. It masks SPI interrupts, clears both SPI
request enables, issues ABORT to the two HWAttrs channels and polls RUN at
most 256 times per channel. It disables SPI1, resets **SPI1's** FIFOs with at
most 256 reset polls, clears only the LCD interrupt bits, and detaches the job
from either the SDK active or completed list under the same IRQ mask. It
releases exactly one SDK power constraint and clears the queued frame counts.
A pending SWI then sees an empty list, preventing a stale callback/semaphore
from acknowledging a later job. Other DMA channels and global mux/priority
configuration are untouched. Successful quiescence re-enables SPI with F4's
continuous-CS handling; SDK transfer setup enables its interrupt masks again.
After a successful ABORT it also sends channel-local INIT, bounded to 256 polls
of RUN/exception and TSTA bus-error status, and restores that channel's JCTL.
TRM SWRU626 pp.1068-1069 / `hw_host_dma.h:1539-1584` explicitly require INIT
after abort/error; interrupt clear does not clear a channel's bus exception.
The re-enabled SPI must be RX/TX empty and !BUSY or recovery is rejected.

The failed write, including any unsent chunks, is dropped and returns -1;
the stream is invalidated with `ST7789_INVALID_TIMEOUT`. `SYS` ends its pending
SPI interval as an error, so `spi_pct` cannot remain stuck at 99%. The first
quiesced timeout leaves the panel ready. LVGL drops the rest of that refresh
and invalidates the whole screen for its next frame without resetting the
panel. A successful **DMA completion** clears the consecutive-timeout flag;
window commands, mode changes and automatic panel initialization do not.
If the next DMA also times out, or quiescence fails, the existing error path
marks the panel not ready and sets `latched=1`. LVGL keeps servicing its queue
and stops automatic panel-init attempts while latched. Explicit `LCD INIT`
rearms a quiesced display; `LV RESUME` returns ownership. Failed abort/reset
requires a board reset, since reusing buffers or closing an unquiesced channel
would be unsafe. Lifetime counters and the last snapshot survive LCD INIT.

`recovered` counts successful hardware quiescence accepted for another attempt,
not proof that the next frame reached the panel. `latched` is a flag, and
`consecutive` records the outstanding first timeout. `count` is lifetime DMA
timeouts. Cancellation itself never prints or allocates.

## Snapshot register inventory

Definitions come from `source/ti/devices/cc35xx/inc/hw_memmap.h`, `hw_spi.h`,
`hw_host_dma.h` and `hw_soc_aaon.h`; these are the SDK's TRM register maps.
Each raw row prints its absolute address and 32-bit value. No read-to-clear or
write-only register is sampled. SPI base comes from HWAttrs (SPI1 is
`0x41230000`); channels come from the same handle's `txDmaChannel` and
`rxDmaChannel`. For channel n, **C = 0x41a01000 + n * 0x1000**.

| Register | Address | Meaning |
|---|---|---|
| SPI IMASK | base + 0x44 | Enabled SPI interrupt sources |
| SPI RIS | base + 0x48 | Raw SPI interrupts, including DMARX/DMATX |
| SPI MIS | base + 0x4c | Masked SPI interrupts |
| SPI DMACR | base + 0x114 | RX request enable bit 0; TX request enable bit 8 |
| SPI STA | base + 0x160 | TX empty bit 0, TX not-full bit 1, RX empty bit 2, BUSY bit 4 |
| SPI CTL0 | base + 0x100 | Frame size DSS, format, continuous CS, FIFO reset |
| SPI CTL1 | base + 0x104 | SPI enable and controller/peripheral configuration |
| DMA CHCTL0 | 0x41a00000 | Peripheral selection nibbles for channels 0..7 |
| DMA CHCTL1 | 0x41a00004 | Peripheral selection nibbles for channels 8..13 |
| DMA PRIOCFG | 0x41a00018 | Priority enable bit 0, priority channels bits 8..11/16..19, maximum priority blocks bits 24..28 |
| DMA SIMASK / SRIS / SMIS | 0x41104000 / 0x41104014 / 0x41104018 | Secure-bank DMA interrupt mask, raw and masked status |
| DMA NSIMASK / NSRIS / NSMIS | 0x41105000 / 0x41105014 / 0x41105018 | Nonsecure-bank DMA interrupt mask, raw and masked status |
| CHn STA (TX and RX) | C + 0x00 | HWEVENT bits 0..2: 0 processing, 1 done, 2 abort, 4 exception; FSM bits 8..11; RUN bit 16 (includes pending arbitration) |
| CHn TIPTR (TX and RX) | C + 0x04 | Current input/source address |
| CHn OPTR/TOPTR (TX and RX) | C + 0x08 | Current output/destination address |
| CHn TCTL (TX and RX) | C + 0x0c | Programmed transfer byte count and burst-request control |
| CHn TSTA (TX and RX) | C + 0x14 | Latched bus error bit 0 (requires INIT), word/block offset bits 8..15, remaining byte count bits 16..29 |
| CHn JCTL (TX and RX) | C + 0x1c | Word size bits 0..1, arbitration block words 16..21, request bypass 26, FIFO source/dest 27/28, direction 29, clear-at-job-start 30 |

The host-DMA map has no separate global error or live request-level register:
errors are reported in each channel's STA.HWEVENT; enable/run is STA.RUN;
request routing/bypass is CHCTL/JCTL and peripheral request enable is SPI
DMACR. CHnTCTL2 at C+0x10 is write-only (RUN/ABORT/INIT commands), so reading it
would not reveal the last command. The global interrupt rows plus both channel
exception/status words capture the documented status/error interfaces.
Elapsed microseconds use SYSTIM TIME1U at `0x411e2104` (unsigned wrap-safe delta).
Job fields identify bits, native/wire order (0/1), CPU staging, job bytes,
actual clock and the caller's x/y/width/height window. HIF rows distinguish
CPU bounce counters from HIF call counters, active direction and last error.

Remaining bytes with RUN and FSM=8 (pending arbitration) point toward service
starvation; abort/exception bits point toward a stopped/failed channel; zero
remaining with missing SPI DMARX points toward completion propagation. A bad
CHCTL/JCTL value or mismatched pointers would show reconfiguration. A single
snapshot distinguishes these cases but cannot establish who changed a register
or prove arbitration starvation over time. Save the complete output from each
reproduction before another timeout overwrites it. No new chip-limit claim is
made until that evidence establishes the cause.

## Console dependency and success cost

The `lvgl` task used to sleep forever in `st7789_wait`. The console/app task
then slept forever in `lvport_submit` waiting for that task's reply: upload
handoff (`asset_service_poll` -> `lvport_asset_pause`) and any `LCD` command
(implicit LV PAUSE) reach this path. Direct LCD tests/video also wait on DMA
in the app task. HTTP can wait for the app's upload handoff, explaining why it
can stop while ping still runs. `FLASH STRESS` itself is a background worker;
the reported trigger alone does not identify which task owned the stalled job.

Queue sends are now nonblocking, ordinary LV replies/startup wait <=5 s, and
explicit BENCH/PROF requests add their requested run duration to that margin.
A timeout retains pending ownership of response and input-injection storage;
later requests are refused until its late reply is consumed, never accepted
as the reply to a different request. Failed LCD pause prevents direct access.
`LCD STATS` and `LCD TIMEOUTS` bypass LVGL and the upload-busy gate, including
when not ready. `SYS CPU` already bypassed both. `WIFI STATUS|STATS` now pass
the upload gate too; their existing Wi-Fi worker/SDK path is independent of
LCD and is not a watchdog for a separately stalled radio SDK.

On success there is no snapshot, formatting, extra semaphore operation or
scheduler hop. Per DMA job there is one TIME1U load, timeout/tick metadata and
a consecutive-state clear. At 40 MHz timeout calculation takes its integer
20 ms fast branch without division. A normal full frame adds eight timestamp
loads and eight small metadata updates; no intentional delay or SPI traffic
is added. Exact cycle/frame_us impact cannot be claimed without hardware;
compare `LCD RAW 100` with F4's ~23,285 us dtcm8 / ~23,302 us dmem16 and
`LCD BENCH 100` with ~25,713 us dtcm8. At low SPI rates the timeout calculation
uses one 32-bit division per job. Register reads/cancel/list cleanup occur
only on failure. Tests exercise the actual driver with fake registers, SDK
object, callback and semaphore, including the expiry/completion race,
late-SWI list, first recovery, consecutive latch, intervening success,
non-default channel numbers, snapshot/format, stuck ABORT and stuck FIFO reset.

## Reviewer board procedure

1. Save `LCD RAW 100`, `LCD BENCH 100` and `LCD TIMEOUTS` before joining load.
   Initially expect `LCD TIMEOUTS count=0 recovered=0 latched=0 consecutive=0`.
2. Join Wi-Fi using the existing procedure and, from a separate terminal,
   repeat `python tools/radioload.py <ip> --upload build/av.bin --ping`
   (the reviewer's 4.7 MB pack). About two seconds into each upload issue
   `FLASH STRESS 2` on the console (test firmware), or repeat M1 perfrun's
   wifi-upload scenario. Keep going: the original failure is intermittent.
3. Request `LCD TIMEOUTS`, `SYS CPU`, `WIFI STATUS`, `SYS STATS`, then
   `LV STATS`. A recovered failure should show `count=1 recovered=1 latched=0`
   and all register/HIF rows. `consecutive` is 1 until the next successful
   DMA; by the time the command is entered it will normally be 0. `bytes`
   is <=16382 and `timeout_ms=20` at 40 MHz. Raw values depend on the cause;
   the known hung SPI state would print IMASK=00000181, RIS=00000070,
   DMACR=00000101 and STA=0000000f **from before cancellation**.
4. Recovery worked if the prompt/echo continues, LV frame count advances,
   picture refreshes correctly after at most a dropped refresh, subsequent
   uploads/status work and SYS's SPI busy fraction falls when drawing stops.
   `spi_errors` increases per failed job; it must not stay at 99% forever.
   A second immediate failure should show `count=2 recovered=1 latched=1`;
   diagnostics still answer and no automatic init loop occurs. Save output,
   stop load, then `LCD INIT`, `LCD TEST`, `LV RESUME`. If quiescence itself
   failed, LCD INIT remains refused; reset the board before further testing.
5. Check `LCD TEST`, all three `LV MODE`s, `LCD HZ` changes and video/A/V
   playback, then repeat RAW/BENCH without load. No throughput regression is
   expected; board measurements remain required to establish that acceptance.

## Validation

Build/test and size results are recorded in `docs/firmware.md` and the
generated region report in `docs/memory-map.md`. Firmware builds must be
sequential because the wrapper uses a shared `build/fw` directory.

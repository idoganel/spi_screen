# M1c: LCD DMA abort attribution

Implemented offline by Codex, 2026-11-20; board results and the working
probe method added by the reviewer the same day. This is an experiment, not an M1d fix.
M1b's deadline, cancellation, latch and successful transport are unchanged.
No hardware, probe, COM port, network, secrets or git writes were used.

## Board results (reviewer, board #2X, 2026-11-20)

**The writer is the TI SPI driver's RX-overflow cancel.** With the linked
ABORT-only watch, LVGL running and 1 MB/s UDP, the two foreign halts both
stopped in

`IRQ 5 -> HwiP_dispatch -> SPIWFF3DMA_hwiFxn -> SPIWFF3DMA_transferCancel -> DMAWFF3_disableChannel`

(PC `DMAWFF3_disableChannel+0xe`, LR `SPIWFF3DMA_transferCancel+0x53`). The
interrupted thread was the Wi-Fi `transport` task inside `wifi_hif_read`
(stacked r0=11, r1=0x41a01000, r2=0xb000: HIF channel 11). The third halt was
our own M1b `st7789_cancel`, after the timeout (positive control). The
callback counters agree: `LCD DMA STATUS failed=7 short=7` against
`LCD TIMEOUTS count=7` in the same session, and `failed=4`/`count=4` in a
probe-free run.

Mechanism: in SPI controller mode TX keeps clocking what is already in its
FIFO. When the RX DMA request is not served for more than about a FIFO depth
of frames (about 1.6 us at 40 MHz, 8-bit) while HIF channel 11 moves receive
data, RX overflows; `SPIWFF3DMA_hwiFxn` marks the job FAILED and cancels it
(`SPIWFF3DMA.c:378-388`). The callback reached us, but only after the 20 ms
deadline had already fired; why the SWI completion is that late was not
decomposed. M1b's recovery handles it. The reviewer's earlier "ruled out"
note (DMACR/IMASK still set) was wrong: the snapshot is taken after the
cancel and its final `initHw`, so it does not show the pre-cancel state.

**DMA priority prevents it.** Same load, 120 s each, probe detached:

| `LCD DMA PRIO` | LCD jobs | SDK cancels (`failed`) | Timeouts | Display |
|---|---|---|---|---|
| boot (`1f0f0f00`, priority off) | ~1,500 until latch | 4 | 4 | latched off |
| `lcd` (`08010001`: CH0 first, CH1 second, 8 blocks) | ~7,100 | 0 | 0 | running |

With priority on, Wi-Fi stayed up (`rx_failed=0`). 27 back-to-back 4.7 MB
pack uploads all succeeded at 689 KB/s average with 0% ping loss and no LCD
failures, although LVGL is paused for most of an upload handoff, so the
UDP run is the real coexistence test. `/status` polls time out while an
upload holds the HTTP server (25 of 27), as before.

**Firmware monitor tracer: not usable on CC35xx.**
- Normal boot: `DAUTHSTATUS=0x000000aa`: secure and non-secure, invasive and
  non-invasive debug all "implemented, disabled". The comparator never sets
  MATCHED and DebugMon never fires (`reason=7`, MON_EN set, no IRQ mask).
- With the TI debug token (`flash.ps1 -Debug`): `DAUTHSTATUS=0xff`, but
  `DEMCR.SDME=1` routes DebugMonitor to the Secure world, so this
  Non-secure app cannot take it (`reason=3`), even after the probe clears
  C_DEBUGEN.
- The first draft also used MATCH 0b0110 (reads) for writes; fixed to
  0b0101. The `CC35_DMA_TRACE` build stays as an opt-in record of this;
  the counters, first snapshot and priority switch work in every build.

## Builds and commands

`CC35_DMA_TRACE=0` is the default; `=1` includes the monitor and eight-entry
ring. Only literal 0/1 are accepted, like `CC35_FLASH_RADIO_TEST`. Combine them:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables 'CC35_DMA_TRACE=1'
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables 'CC35_DMA_TRACE=1 CC35_FLASH_RADIO_TEST=1'
# Last build for flashing must be TRACE ONLY, not the radio-test variant.
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables 'CC35_DMA_TRACE=1'
```

All following console commands bypass LVGL ownership/upload handoff:

| Command | Output/effect |
|---|---|
| `LCD DMA TRACE` | Monitor availability and lifetime starts/abort-or-INIT/foreign counts, configuration count, handler maximum microseconds, oldest-to-newest retained events |
| `LCD DMA TRACE clear` | Prints the current history, then clears only the live ring; lifetime counts and last-foreign timestamp survive |
| `LCD DMA STATUS` | Lifetime callback completed/failed/canceled/CSN-deassert/other and `count < requested` counters; local M1b cancel detaches without invoking a callback and does not increment these |
| `LCD TIMEOUTS FIRST` | Current lifetime recovery counters, first timeout's job/register/HIF/trace context |
| `LCD TIMEOUTS` / `LCD STATS` | Current lifetime counters and last timeout's context |
| `LCD DMA PRIO status` | Captured boot value, current PRIOCFG, actual TX/RX channels and decoded fields |
| `LCD DMA PRIO lcd` | Set TX first, RX second, eight-block maximum priority run |
| `LCD DMA PRIO off` | Restore **exactly** the first SPI-open PRIOCFG value, including reserved fields |

PRIOCFG is captured once, after SPI's DMA initialization, without a write.
The generated handle currently has TX=1/RX=0; tests deliberately use 4/5.
With boot `1f0f0f00`, `lcd` should produce `08000101` for TX=1/RX=0.
Before a handle exists, priority status says `ready=0` and makes no writes.

## Security and availability

The application uses the Non-secure address map and startup: linker
`firmware/cc35xx/cc35xx_freertos.cmd:45`, the NTZ/non_secure port selected in
`firmware/cc35xx/makefile:96`, and authenticated **Non-secure** debug policy in
`firmware/cc35xx/spi_screen.syscfg:94-96`. `FreeRTOSConfig.h`'s
`configRUN_FREERTOS_SECURE_ONLY=1` does not establish CPU security state: this
NTZ port does not implement per-task TrustZone contexts. SDK startup
`kernel/freertos/startup/startup_cc35xx_ticlang.c:58,111` sets this state's
VTOR; generated `build/fw/syscfg/ti_freertos_config.c:125-126` initially points
DebugMon to the spin handler. The tracer installs `DebugMon_Handler` using
SDK `driverlib/interrupt.c:107-134` (`IntRegister`, existing RAM vector table).

SDK paths below are relative to
`C:/ti/simplelink_wifi_sdk_10_20_00_39/source/ti/`:

* `devices/cc35xx/cmsis/core/core_cm33.h:2016-2029`: DEMCR.SDME[20]
  selects Secure DebugMon, MON_EN[16] enables monitor exceptions.
* `.../core_cm33.h:1992-1993,2058-2069`: DHCSR.C_DEBUGEN[0];
  DAUTHCTRL's four Secure authentication override/select bits. They do not
  grant Non-secure software Secure debug access. We read, never write,
  authentication or SDME. Non-secure reads can be RAZ; readback alone is
  insufficient proof of permission.
* `.../core_cm33.h:1191-1192,1271-1284`: NUMCOMP[31:28],
  FUNCTION.MATCHED[24] (read clears), DATAVSIZE[11:10], ACTION[4], MATCH[3:0].
  ARMv8-M address-write match=6, word size=2, debug-event action=1, combined
  FUNCTION=`0x815` (MATCH 0b0101 = data address, writes; the first draft used 0b0110 = reads, and its board self-test failed). V7-M MASK/DATAVMATCH layouts are not used.
* Board TRM text `doom_cc35/build/trm.txt:1372-1383,4054-4142,4723-4774,4981-5024`
  describes authentication, monitor routing and DWT. The TRM lists four
  comparator register pairs but its reset NUMCOMP is zero; the actual number
  is **not known offline** and is always read at runtime.

Initialization refuses halting-debug ownership (`C_DEBUGEN=1`), Secure
monitor routing visible as SDME=1, fewer than two comparators, an existing
monitor, or occupied comparators. It sets TRCENA/MON_EN, priority zero, and
first watches a private RAM word. One bounded CPU store and 64 NOPs test
actual delivery to our vector. Failure disables our comparator/MON_EN and
requires the probe fallback; the tracer does not silently claim zero aborts.
Successful self-test is necessary evidence of Non-secure monitor usability,
not proof of access to Secure code. If a debugger attaches later, every status
capture reports `enabled=0 C_DEBUGEN=1 reason=2` with preserved history.

Status reason: 0=ready/not yet initialized (check enabled/self_test),
2=halting debugger, 3=Secure routing, 4=insufficient comparators,
5=another owner, 6=configuration readback failed, 7=self-test/delivery failed.
The default build reports `reason=build-disabled` without touching DWT/DCB.

## Comparator allocation and event interpretation

Allocation uses the **actual handle's** HWAttrs and at most six comparators:

| Slot preference | Register | Reason |
|---|---|---|
| 0 | TX TCTL2 (`0x41a01010 + tx*0x1000`) | RUN/ABORT/INIT commands |
| 1 | RX TCTL2 (same formula) | Dummy RX can be aborted separately |
| 2 | TX channel's CHCTL0/1 | Disconnect/reroute LCD's peripheral requests |
| 3 | TX JCTL (`0x41a0101c + tx*0x1000`) | Change direction, request bypass, word/block/FIFO configuration |
| 4 | RX JCTL | Same for RX, if available |
| 5 | RX channel's CHCTL0/1, if different | Handles in different mux banks; duplicates omitted |

Thus four available comparators watch both command registers, CHCTL0 and
**TX** JCTL on this board. RX JCTL is an explicit coverage gap with four.
Comparators beyond the two command, two channel-configuration and distinct
mux registers are left unused: pointer/length changes are not documented
ABORT/INIT or request-disconnect mechanisms in this controller.
No linked data-value comparator is assumed: the supplied CMSIS/TRM maps give
capability/field positions but no verified linked-value configuration for this
core. The fallback classifier samples STA/TSTA and SPI DMACR instead.

`devices/cc35xx/inc/hw_host_dma.h:1380-1426,1534-1552,1555-1584,1604-1727`
defines STA.RUN[16], HWEVENT[2:0], write-only TCTL2 and JCTL. Commands
RUN=1, ABORT=2, INIT=4 are in `driverlib/dma.h:167-169`.
`drivers/dma/DMAWFF3.c:54-62` promises abort within eight DMA clocks.
Exception entry and the following register reads provide that delay without
an unbounded poll. RUN=1/HWEVENT=0 plus SPI requests enabled is counted as a
start and not retained. Stopped HWEVENT=2 is ABORT; stopped zero status is
`INIT?`. Other states are retained as UNKNOWN, never thrown away as starts.
This cannot recover the value of a write-only register or distinguish a very
short completed RUN from an INIT with certainty.

JCTL setup writes happen on normal jobs. They are ignored unless the relevant
value changes while an LCD job is outstanding **and** SPI DMA requests remain
enabled. CHCTL comparison masks only this handle's LCD channel nibbles.
Suspicious live configuration changes get CONFIG events and a separate
`configs` lifetime count; they do not contaminate `foreign` abort/INIT count
or `foreign_age_us`. A CONFIG row's `value/previous` are masked routing values
or full JCTL. They are zero for write-only TCTL2 events.

The handler records SYSTIM.TIME1U (`inc/hw_systim.h`, offset 0x104), channel
STA/TSTA/DMACR, stacked PC/LR/xPSR, EXC_RETURN and active ownership. xPSR[8:0]
is the **interrupted** exception: zero=thread, external IRQn=IPSR-16.
EXC_RETURN[2] identifies PSP/MSP; raw [6]/[0] preserve stack/handler security
state. Core-register frame offsets follow SDK
`kernel/freertos/exception/ExceptionArmV8M.c:115-160` and
`Exception.h:48-67`, including extended/lazy floating-point frames.
In thread mode only, a bounded 15-byte copy uses `pcTaskGetName(NULL)`;
`source/third_party/freertos/tasks.c:2340-2348` is a current-TCB/name getter,
without locks, allocation or scheduling. Task names are copied into the ring.

Our complete cancel function has its own linker output section/range, so
`ours=1` uses a PC range including cold blocks and epilogue, not an activity
flag. Our ABORT/INITs remain logged. The snapshot/ring copy uses PRIMASK because
DebugMon priority zero can preempt the normal BASEPRI lock. Snapshot capture
occurs **before** local cancel; use live TRACE afterwards to see that cancel.
`foreign_valid=1 foreign_age_us=N` is the unsigned microsecond delta from the
last foreign command event to timeout capture; valid=0 means no such event,
not a zero-microsecond interval. Clearing history does not clear that lifetime
timestamp. Deltas are modulo 2^32 (~71.6 minutes).

## Boundedness, overhead and blind spots

The handler never prints, allocates, takes a kernel lock or blocks. It scans
at most six comparator FUNCTIONs, retains at most one event per comparator,
copies at most 15 task-name characters, and overwrites an eight-entry ring.
Priority zero preempts SDK/FreeRTOS BASEPRI critical sections:
`kernel/freertos/dpl/HwiPWFF3_freertos.c`'s HwiP_disable enters the FreeRTOS
critical section (`HwiPWFF3_freertos.c:185-202`), not PRIMASK. It cannot preempt PRIMASK/FAULTMASK, NMI,
HardFault, Secure execution with priority masking, or an equal-priority ISR.
Stores in such regions can be delayed, coalesced or missed. Timing is an
observation time, not necessarily the exact store time. Ring copies briefly
mask all interrupts and can themselves coalesce matches.

Watchpoints are imprecise: an immediately delivered stacked PC can be several
instructions beyond the store. There is **no finite instruction/byte bound**
when masked or higher-priority execution delays delivery. Inspect preceding
instructions and the caller using matching `.out` symbols; do not simply
subtract two. Ours/foreign is only as reliable as that PC. Multiple writes
before delivery lose ordering/values, and another writer can change STA
before it is sampled. No foreign event before a timeout is evidence against
an observable Non-secure CPU store only; it cannot establish a non-CPU cause.

The status `handler_max_us` measures from the handler's first TIME1U read to
its final read (one-microsecond resolution), excluding entry/exit and including
preemption. It is a board diagnostic, not an offline timing measurement.
The TI `-Oz` disassembly (`build/m1c-trace-dis.txt`,
`build/m1c-diag-dis.txt`) bounds a normal single-RUN hit conservatively to
**320 executed instruction slots** with up to six comparators: bounded
fixed entry/exit and scan, one straight-line event setup/classifier and one
counter increment. That path calls no memset, task getter, recorder or UART.
Two independent RUN hits per job therefore add at most 640 software
instruction slots (320,000 slots/s at 500 jobs/s), plus architectural exception
entry/return and memory/bus wait states. Coalesced two-RUN delivery is bounded
by 600 slots. These are instruction bounds, **not** cycle or microsecond
bounds: stalled bus accesses/preemption cannot be bounded offline. The
one-microsecond status measurement lets the reviewer check the actual cost.
The compiled monitor reserves 128 bytes of software stack before calls, in
addition to hardware stacking and the short name getter/ring-copy call paths;
check the ISR stack margin on the board, particularly with a nested interrupt.
There are normally two TCTL2 hits per SPI job (~1000 hits/s at 500 jobs/s),
plus watched normal configuration writes; these can change the reproduction.
The default build contains no handler/ring/start hook and never touches DWT.
Its success-only addition is callback counters: a small status dispatch and
one 32-bit read/increment/write, plus a short-count comparison. The compiled
default callback has ten instruction slots from its status read through
the counter update (one predicated arm is skipped), plus the short-count
comparison, and reuses the original count/status loads afterwards. A normal
full-count completion adds fewer than 20 integer instruction slots;
it introduces no wait, bus transaction to the LCD or scheduler hop. Exact
flash wait-state and board cycle cost must be measured, not inferred as an
instruction-per-cycle result.

## SDK/source writer inventory

Paths in this table are relative to the SDK `source/ti/`. These are all
source-level host-DMA command/mux writers and their callers found by scanning
the installed `.c/.h` files; declarations/read-only getters are excluded.
CC37xx's duplicate driverlib is present but not selected for this target.

| Path:line | Write / callers / channel provenance |
|---|---|
| `drivers/dma/DMAWFF3.c:130` | Only issueCmd store; disableChannel at 52-55 sends ABORT, initChannel at 98-101 sends INIT; **no range validation here** |
| `drivers/dma/DMAWFF3.c:118-119` | initHw disconnects **all** mux channels; reached once from init at 82-90, called by SPI at 1652 and PDM at 358 |
| `devices/cc35xx/driverlib/dma.c:76` | DMAInitChannel's shared CHCTL read/modify/write; asserts channel<14 but does not lock competing RMW callers |
| `devices/cc35xx/driverlib/dma.c:146-147` | DMAStartTransaction RUN; includes channel-7 +0x20 workaround at 140-142, irrelevant to audited LCD/UART/HIF assignments |
| `drivers/dma/DMAWFF3.h:259-265,280-283,322-329` | Inline configure/connect/start forward channel unchanged to driverlib |
| `drivers/spi/SPIWFF3DMA.c:350,356` | Start RX/TX from this SPI HWAttrs |
| `drivers/spi/SPIWFF3DMA.c:396-397,885,899` | RXOVF-without-job and transferCancel ABORT both HWAttrs channels |
| `drivers/spi/SPIWFF3DMA.c:1347,1350` | initHw connects RX/TX from HWAttrs |
| `drivers/uart2/UART2WFF3.c:593,668` | RX/TX start from local copies of HWAttrs channels |
| `drivers/uart2/UART2WFF3.c:741,752,825,841` | dmaStopRx/dmaStopTx ABORT/INIT use HWAttrs rxDmaChannel/txDmaChannel (definitions 689/819) |
| `drivers/uart2/UART2WFF3.c:1301,1303,1316,1319` | initHw RX ABORT/INIT then RX/TX connect; range check 1297, channel copies from HWAttrs |
| `drivers/pdm/PDMWFF3.c:359,362-363,486-487,527,586,669,701,765,849` | Open/transfer/completion/stop/error/close ABORT/INIT/start/mux use hwAttrs->dmaChannel; PDM not configured here |
| `drivers/sd/SDWFF3.c:1436,1521` | Read/write RUN from SDWFF3_hwAttrs_P->DmaChannel; SD not configured here |
| `drivers/sdio/SDIOWFF3.c:332,346,435,439,441,448-449,460-464` | TX/RX RUN, ABORT, mux, INIT from SDIOWFF3_attrs_P; SDIO not configured here |
| `drivers/net/wifi/wifi_platform/cc35xx/plat/hif.c:178,355,498` | Configure mux and read/write RUN from dmaChannel argument; bus_hif.c:37,50,96,136,189 supplies channel **11** |

Additional watched JCTL writers: driverlib `dma.c:104`, inline
`dma.h:446,467,489`; SPI configure `SPIWFF3DMA.c:1513,1516,1663-1664`
and FIFO toggles `1103,1113`; UART `590,661`; PDM `361`; SD `589,661`;
SDIO `219,248,307-308`; HIF `179,354,496`. HIF completion loops at
`hif.c:362-374,505-521` spin/assert; they do not abort other channels.

Our only command writer is `platform/cc35xx/st7789.c:154,162` (bounded M1b
cancel, HWAttrs channels); it restores JCTL at 169. The new priority command
writes only PRIOCFG, never CHCTL/TCTL2; the tracer only programs CPU DWT/DCB.
The timeout reader and portable tests contain register addresses without
hardware writes. No project path hardcodes a command to channel 0/1.

**Potentially wrong arguments:** every public channel-taking API can be
misused, particularly unvalidated DMAWFF3 issueCmd and driverlib assertions
when compiled out. No wrong actual channel was found in the readable SDK
callers: generated LCD=0/1, UART=2/3, HIF=11 are distinct. Corrupted HWAttrs,
stale shared CHCTL RMW, ROM and prebuilt Wi-Fi library code remain candidates;
the source inventory cannot cover opaque binaries. An address watchpoint
catches a visible CPU store regardless of which source/library emitted it.

## Priority experiment

`inc/hw_host_dma.h:1314-1369` and TRM section 11.4.3
(`trm.txt:35784-35818`) define every non-reserved field:

| Field | Meaning and chosen value |
|---|---|
| PRIOEN[0] | 0=normal arbitration; 1=use priority channels |
| CH1ST[11:8] | Highest priority channel = handle TX |
| CH2ND[19:16] | Second priority channel = handle RX |
| MAXBLOCKS[28:24] | Maximum consecutive priority **blocks**, then a round-robin channel wins; 31 means unlimited; experiment uses 8 |
| All other bits | Reserved; preserved from boot |

HIF 11 stays round-robin, below both LCD channels. Eight one-word LCD blocks
then allow one normal contender an arbitration opportunity; this is not a
per-channel wall-time or fairness guarantee. HIF transfers four 32-bit words
per block (`hif.c:43-45,179`) and spins waiting for completion, so unlimited
priority could stall the CPU in HIF. The finite cap intentionally avoids that
setting. Request availability, other contenders and the two priorities still
affect service. Default and `off` use the exact boot value.

## Reviewer procedure and probe fallback

After successful rebuild/sign/audit, leave `build/fw` as TRACE ONLY. Flash
without halting debug, then cold power-cycle to clear C_DEBUGEN from any
earlier attach:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1
```

On the console, before load capture, in order:
`LCD DMA TRACE`, `LCD DMA STATUS`, `LCD DMA PRIO status`,
`LCD TIMEOUTS FIRST`, `LCD TIMEOUTS`, `WIFI STATUS`, `LV STATS`.
Require `enabled=1 MON_EN=1 C_DEBUGEN=0 self_test=1`, at least two comparators;
otherwise save the reason and use the probe. Join with the existing volatile
command `WIFI JOIN WPA2 <ssid-utf8-hex> <password-utf8-hex>` (or WPA3/OPEN as
appropriate; do not save credentials in logs). Confirm `WIFI STATUS` gives an
IP. Keep LVGL running (`LV RESUME`), then on the reviewer's load host:

```text
python <scratch>/udpblast.py <ip> 60 1000
```

During/after that 60-second run capture, in order: `LCD TIMEOUTS FIRST`,
`LCD TIMEOUTS`, `LCD DMA TRACE`, `LCD DMA STATUS`, `LCD DMA PRIO status`,
`SYS CPU`, `SYS STATS`, `WIFI STATUS`, `LV STATS`. Save complete outputs.
Expected interpretations:

* Host code aborts: nonzero `foreign`, a pre-cancel snapshot EVENT with
  `ours=0 kind=ABORT` (or `INIT?`), PC/LR resolving to its writer/caller,
  interrupted IPSR/task, active=1, and a plausible foreign_age_us.
* Our cancel only: pre-cancel snapshots show no foreign command; live TRACE
  shows ABORT/INIT with `ours=1` in the cancel section after timeouts;
  callback failed/canceled remain zero unless the SDK also invokes a callback.
* No observable CPU abort: timeout count rises with no preceding foreign
  event, starts continue counting and self-test remains good. This supports
  a non-CPU/hardware hypothesis **subject to the masking/Secure/coverage gaps**;
  it is not proof. A CONFIG event instead points at request reconfiguration.

Then stop load, capture everything **before** `LCD DMA TRACE clear`. Rearm
with `LCD INIT`, `LV RESUME` if latched but quiesced; reset if quiescence
failed. Set `LCD DMA PRIO lcd`, capture its status, and repeat the same
60-second UDP run and output sequence. FIRST intentionally stays the first
timeout since boot; cold-start a second run if independent FIRST snapshots
are wanted. Finish with `LCD DMA PRIO off` and verify exact boot restoration.
Compare RAW/BENCH, callback and timeout counts with monitor disabled/enabled;
do not treat changed timeout rate alone as a fix.

**Probe tool (the method that worked, reviewer 2026-11-20).** Monitor
delivery is not available on this chip (see Board results). Flash with
`scripts/flash.ps1 -Serial <probe> -Debug`, then run

```text
tools/run.bat <repo>/firmware/cc35xx/ccs/cc35x1e_xds110.ccxml <repo>/build/fw/spi_screen.out <stop_flag> [max_halts] [minutes] [linked|plain]
```

Connecting resets the M33 (GEL), so the app boots under the debugger; join
Wi-Fi and start the load after `RUNNING`. The script programs two linked DWT
pairs (address comparator COMP0/COMP2 on CH0/CH1 TCTL2, MATCH 0b1101,
trigger only; value comparator COMP1/COMP3 = 2, MATCH 0b1011, debug event).
Only ABORT writes halt; the ~500 RUN writes per second do not. Each halt
prints PC/LR/xPSR, MATCHED bits, both channels, SPI1 and the interrupted
thread's frame; resolve PCs with `tiarmnm -n`. Codex's first version set CCS
write watchpoints that halt on every job start, which stops LVGL and would
not reproduce the fault; it was replaced. `plain` mode is a sanity check.

## Offline validation

`scripts/check.ps1` was run: 27/29 host tests pass; existing asset pack tests
fail, including WinError 5. `scripts/test-fw-host.ps1` passes 13/13 at MSVC
Win32 `/W4 /WX`, covering decoder/formatter, priority reserved bits and all
channel pairs, ours/foreign/start/config classification, ring overwrite order,
first/last retention, actual driver callback/timeout/priority hooks, default
and trace-enabled console bypass, and CCS API fakes without importing CCS.
Default, trace and trace+radio builds were run sequentially. Every project
C source compiles with zero warnings; all stop at existing `.incbin` asset
access before link/sign/audit. A relocatable TI link validates cancel-range
section syntax separately. `build/m1c-{default,trace,trace-radio}-build.log`
preserve the attempts. Full build-size deltas and a flashable final tracer
image remain **unavailable**, not zero or unchanged. See `docs/memory-map.md`.
The last trace-only attempt (`build/m1c-final-trace-build.log`) has the same
failure. Do not flash stale M1b `.out`/signed files from `build/fw` as M1c.

# M1c: who aborts the LCD DMA channels (chip-limits #9)

**Starting point:** the latest commit (M1b and FR1 results are in). Read first:

- `AGENTS.md`
- `docs/chip-limits.md` #9 (corrected 2026-11-20) and `docs/m1b-dma-timeout.md`
- `platform/cc35xx/st7789.{c,h}`, `st7789_diag.{c,h}`, `lcd_console.c`
- `firmware/cc35xx/makefile`, which shows how `CC35_FLASH_RADIO_TEST` is wired as a 0/1 variable
- SDK, read-only, under `C:/ti/simplelink_wifi_sdk_10_20_00_39/source/`:
  - `ti/drivers/spi/SPIWFF3DMA.c`, `ti/drivers/dma/DMAWFF3.c`
  - `ti/drivers/uart2/UART2WFF3.c`
  - `ti/devices/cc35xx/driverlib/dma.{c,h}`, `ti/devices/cc35xx/inc/hw_host_dma.h`
  - `ti/devices/cc35xx/cmsis/core/core_cm33.h` (DWT, CoreDebug/DCB, DebugMonitor)
  - `ti/drivers/net/wifi/wifi_platform/cc35xx/plat/hif.c`
- Board TRM text: `C:/Users/ido42/Documents/Repos/doom_cc35/build/trm.txt`, the host DMA chapter. It is read-only.

## Evidence so far (board #2X, 2026-11-20, `LCD TIMEOUTS` after 1 MB/s UDP)

**Channel state at the timeout:**
- CH0 (TX) and CH1 (RX) both show STA=0x00000402: HWEVENT=2, "aborted by SW", with RUN clear.
- Bytes left: TSTA shows 0x0912 for CH0 and 0x0913 for CH1, out of 16,320, with no bus error. The two channels stopped in lockstep.

**SPI state at the timeout:**
- IMASK=0x181, RIS=0x70 (no RXOVF), DMACR=0x101, STA=0x0f (idle and empty).

**DMA routing and HIF:**
- CHCTL0=0xffff1133 and CHCTL1=0x00ffbfff: the LCD is still routed on channels 0/1 and HIF on 11.
- PRIOCFG=0x1f0f0f00, so priority is disabled.
- HIF errors=0.

**Rate:** 5 timeouts in 60 s.

**Conclusion so far:** the SDK SPI cancel (RX overflow → `SPIWFF3DMA_transferCancel`) did **not** run. It would have cleared DMACR, disabled every SPI interrupt and reinitialized the SPI. Something aborted both channels behind the SPI driver's back.

**Candidates:**
- any `DMAWFF3_disableChannel`/`DMAWFF3_issueCmd` caller with a wrong channel;
- inline driverlib or ROM code;
- the prebuilt Wi-Fi libraries;
- a non-CPU bus master or a hardware abort condition.

This task produces the evidence. It does **not** fix the bug; M1d will.

## Deliverables

### 1. Abort tracer (opt-in build `CC35_DMA_TRACE=1`, default 0)

Add it as a makefile variable validated like `CC35_FLASH_RADIO_TEST`. It must be combinable with the radio-test flag. The default image must be byte-for-byte unaffected in behaviour, and must not grow beyond trivial stubs.

**Mechanism:**
- Use the Cortex-M33 DWT data-address watchpoints in **monitor mode**: set `DEMCR.MON_EN` and handle `DebugMon_Handler`. Do not use halting debug.
- Watch CPU writes to the write-only command register `CHnTCTL2` of the two channels the SPI handle actually holds (`hwAttrs->txDmaChannel` and `rxDmaChannel`).
- Use the remaining comparators on whatever else can abort or disconnect a running channel, according to the TRM and `hw_host_dma.h`. Examples: `CHCTL0`, or that channel's `JCTL`. Read the number of comparators from `DWT->CTRL.NUMCOMP`, and justify each choice.

**Telling an abort from a start:** `CHnTCTL2` is also written for every job start (RUN). Separate ABORT/INIT writes from RUN writes:
- with a linked data-value comparator, if this core supports it;
- otherwise, in the handler, by reading the channel's STA (abort completes within 8 DMA clocks) and the SPI DMACR.
- Starts must cost little: about 500 jobs/s during LVGL. Measure the handler cost or bound it.

**What each recorded abort/INIT event holds** (ring of at least 8, plus a lifetime count):
- time (SYSTIM TIME1U);
- channel, and STA/TSTA after the write;
- stacked PC, LR and xPSR (IPSR = which exception was active), plus EXC_RETURN, to tell thread from handler and MSP from PSP;
- the FreeRTOS task name if in thread mode;
- whether an LCD job was active, and whether the writer is our own `st7789_cancel` (PC range), which must still be logged but marked as ours.

Data watchpoints are imprecise, so document how far the stacked PC can be from the store.

**Rules:**
- The handler must be bounded, must not print and must not allocate. It must work with interrupts at any priority. If the hardware can't preempt a masked region, say so.
- **Security state:** determine from the SDK/CMSIS/startup whether the app runs Secure or Non-secure, and whether DebugMon/DWT is usable from that state (`DEMCR.SDME`, `DAUTHCTRL`). If it is not usable, say exactly why and fall back to deliverable 4.
- **Debugger interplay:** if `DHCSR.C_DEBUGEN` is set (debugger attached since power-on), monitor mode doesn't fire. Detect this and report it in the status line instead of silently showing zero events.

### 2. Completion-status counters (all builds; cheap)

- In `st7789_callback`, count each `SPI_Transaction.status` value (completed, failed, canceled, CSN-deassert, other) and short counts. This confirms or rules out the SDK RXOVF/cancel path directly.
- Keep the **first** timeout snapshot as well as the last. The board evidence above is from the 5th timeout, so its first-timeout context was overwritten.
- Add the latest tracer events (in `CC35_DMA_TRACE` builds) to the snapshot, plus "µs from the last foreign abort event to the timeout".

### 3. Runtime DMA priority experiment (all builds)

- `LCD DMA PRIO off|lcd|status`. `lcd` gives the LCD channels (TX and RX) priority through `PRIOCFG`; `off` restores the exact boot value.
- Document every field from `hw_host_dma.h`/TRM and say what it does to HIF channel 11 (HIF spins on its own completion).
- The value builder must be a pure function with host tests.
- This is an experiment switch. The default stays the boot value.

### 4. Probe fallback (always deliver; it's small)

A CCS scripting script `tools/dma_abort_watch.py` (with `run.bat`, same conventions as the reviewer's probe scripts) that:
1. sets a hardware write watchpoint on CH0/CH1 `TCTL2`;
2. on each hit, logs PC/LR/IPSR and the written channel STA, then resumes;
3. stops after N aborts.

It runs against the flashed default or tracer image. Codex can't run it; write it from the CCS 21 scripting API docs under `C:/ti/ccs2100`, and say which API calls you could not verify.

### 5. Console, tests, docs

**Console commands** (they bypass LVGL like `LCD TIMEOUTS`):
- `LCD DMA TRACE [clear]`: a status line (enabled, comparators used, C_DEBUGEN, MON_EN, starts seen, aborts total and foreign) plus one line per event;
- `LCD DMA STATUS`: callback-status counters;
- `LCD TIMEOUTS FIRST`.

**Host tests** for:
- the event decode/format;
- the PRIOCFG builder;
- the classifier that separates "ours / foreign / start";
- first-and-last snapshot retention.

**Docs:**
- `docs/firmware.md`: the commands and build flag.
- A short `docs/m1c-dma-abort.md`: mechanism, register/bit sources (file:line), limits, and how to read the output.
- `docs/memory-map.md`: build sizes for the default and tracer images.

## Boundaries

- No git writes. No hardware, COM ports, network or probe. Never open `secrets/`.
- `third_party/lvgl`, doom_cc35 and `C:/ti` are read-only. Do not copy SDK driver sources into the repo.
- AGENTS.md rule 9 (no inline PowerShell bursts; use the scripts).
- Do not change the default LCD transport, the M1b timeout or recovery behaviour, or the FR1 code, beyond the hooks above.

## Acceptance

- [ ] `scripts/check.ps1` passes.
- [ ] `scripts/build-fw.ps1` passes for each build below, run sequentially, with 0 warnings in our files and audits passing:
  - default;
  - `-MakeVariables 'CC35_DMA_TRACE=1'`;
  - `-MakeVariables 'CC35_DMA_TRACE=1 CC35_FLASH_RADIO_TEST=1'`.
- [ ] Report the size and DMEM deltas against HEAD for each build.
- [ ] The default image's LCD path is unchanged on success, apart from the callback counter increment (state its cost).
- [ ] With the tracer on, the per-start overhead is stated, measured on host or derived from the instruction count.
- [ ] Leave `build/fw` holding the **tracer** image (`CC35_DMA_TRACE=1`), so the reviewer can flash it.

## Final message format

1. Files changed.
2. Security state and DWT/DebugMon feasibility: what you found and where (file:line). How many comparators, and what each watches.
3. Every code path in the SDK source and in our tree that can write a host DMA channel command or CHCTL, with file:line. Flag any whose channel argument could be wrong.
4. Exact reviewer board steps:
   - flash command;
   - Wi-Fi join;
   - load: `python <scratch>/udpblast.py <ip> 60 1000`, with LVGL running;
   - which commands to capture, and in what order;
   - expected output when the aborter is (a) host code, (b) our own cancel only, (c) not the CPU (no foreign events before a timeout);
   - then the same run with `LCD DMA PRIO lcd`.
5. Risks: monitor-mode side effects, the watchpoint imprecision, and anything you could not verify offline.

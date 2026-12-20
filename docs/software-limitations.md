# Software limitations and SDK workarounds

This file lists every place where we **change, wrap, bypass or work around**
TI's SimpleLink Wi-Fi SDK 10.20.00.39 (drivers, Wi-Fi stack, SysConfig output,
linker, Toolbox) instead of using it as shipped. Silicon facts and measurements
stay in [chip-limits.md](chip-limits.md); this file says what our code does
differently, where, and what to recheck when the SDK is upgraded.

Rules:

- The SDK tree (`C:/ti/...`) is never edited. Every change lives in our code,
  build flags or linker file.
- Each entry gives the SDK behaviour, what we do instead, where it is, why
  (usually a chip-limits number), and the **upgrade check**: what to verify if
  a new SDK changes that code.
- Add an entry whenever a task bypasses or works around SDK behaviour.
  Offline implementations say "board pending" until measured on the board.

## Summary

| # | Area | SDK piece | What we do | Status |
|---|---|---|---|---|
| 1 | LCD SPI | `SPIWFF3DMA` RX path | Explicit 16 KB DMEM RX buffer only with `CC35_LCD_DMA_SDK=1` | SDK A/B build only |
| 2 | LCD SPI | `SPIWFF3DMA` chip select | Set `CTL0.HWCSN` directly (continuous CS) | in use |
| 3 | LCD SPI | `SPI_transfer` for commands | Polled FIFO writes with a temporary `DSS` change | in use (F4) |
| 4 | LCD SPI | transfer completion / cancel | Own deadline and bounded TX-only cancel; SDK detach retained for A/B | in use (M1d) |
| 5 | Host DMA | `PRIOCFG` (no SDK API) | LCD TX first; X1 flash RX second in TX-only builds | default at first SPI open; `LCD DMA PRIO off` to undo |
| 6 | LCD SPI | RX overflow treated as fatal | **TX-only LCD DMA, bypassing `SPIWFF3DMA` for pixels** | in use (M1d, board-verified) |
| 7 | Wi-Fi HIF | `hif.c` + `XMEMWFF3` PSRAM access | Compile SDK `hif.c` with renamed calls; CPU copy instead of secure uDMA | in use |
| 8 | Wi-Fi logs / libc | `Report`, `syslog`, CIO stdio | Stubs that discard output | in use |
| 9 | Cache | `DCacheFlush()` | Only through `cc35_cache_flush()` with interrupts masked | in use |
| 10 | Flash store | `XMEMWFF3` writes with the radio up | Boot-only writes via NOINIT handoff + soft reset | in use; may relax after M1d |
| 11 | I2S | `I2S_close` / stop | Keep the handle; bounded stop; latch a failed state | in use |
| 12 | Encoder | SDK timer driver (no QDEC) | Register-level GPT1 QDEC | in use (opt-in build) |
| 13 | Linker | Toolbox `FLASH_SIZE` | Fixed app-slot size in our linker file | in use |
| 14 | SysConfig | network_terminal settings | Appended at build time by `configure-wifi.ps1` | in use |
| 15 | SPI0 NOR | `SPIWFF3DMA_flushFifos` resets SPI0 for all instances | Shared task guard for LCD open/close and flash CS windows, read retry | X1 built, board pending |
| 16 | Standalone SIV OTA | PSA FWU scope and CMAC segmented state | Vendor-only FWU adapter, guarded vendor-only commit, fix CMAC asset cleanup | SIV2 built, board pending |
| 17 | I2S + HSM | SDK comment: no I2S while the HSM is in use | **Nothing in the product (optional item)**; opt-in test I2S1 | unverified, test built, board pending |
| 18 | Wi-Fi random numbers | `os_get_random` uses unseeded `rand()` | **Nothing yet (low priority)** | from source and map, not tested on the board |
| 24 | Lite Wi-Fi OTA | PSA FWU, interrupt-masked erase, Toolbox path resolution | Vendor-only FWU, audio drain around erase, staged Toolbox and absolute settings | built, board pending |

## 1. Explicit RX buffer instead of the SDK's DTCM scratch

- **SDK:** SPI is always full duplex. With `rxBuf = NULL`, `SPIWFF3DMA` still
  runs the RX DMA channel, into the 2-byte `object->rxScratchBuf` with FIFO
  (non-incrementing) destination mode (`SPIWFF3DMA.c:1093-1116`). The
  generated driver object lives in DTCM.
- **We do:** only with `CC35_LCD_DMA_SDK=1`, pass `rxBuf = st7789_rx`,
  a 16 KB buffer in DMEM (`.internalRAM.bss.lcd`). The default TX-only
  build does not define this buffer or run RX DMA (#6).
- **Why:** 16-bit SPI DMA to or from DTCM is broken (doom #3, our #1). The
  scratch would be a DTCM DMA target in the 16-bit pixel modes.
- **Cost:** 16,384 B of DMEM that only receives junk from a MISO pin that is
  not connected, plus one DMA write per byte sent.
- **Where:** `platform/cc35xx/st7789.c` (`st7789_rx`, `st7789_start`).
- **Upgrade check:** where the RX scratch lives and whether NULL `rxBuf` still
  starts RX DMA in the optional SDK path.

## 2. Continuous chip select (`HWCSN`)

- **SDK:** leaves the default CS behaviour, which toggles CS per word and
  leaves gaps on the wire.
- **We do:** `st7789_continuous_cs()` sets `SPI_CTL0.HWCSN` with the
  controller disabled. CS then stays low until the TX FIFO is empty
  (TRM 18.3.6).
- **Where:** `platform/cc35xx/st7789.c`.
- **Upgrade check:** whether `SPIWFF3DMA_initHw`/`configSPI` rewrites
  `CTL0` on open, reopen or recovery. TX-only reapplies HWCSN after open and
  cancel, while idle; SDK A/B retains its per-job reapply.

## 3. Polled FIFO command bytes (F4)

- **SDK:** every `SPI_transfer` is a DMA job with a callback. A window setup
  (CASET/RASET/RAMWR plus parameters) took 5 DMA round trips.
- **We do:** write command and parameter bytes straight to `TXDATA` with the
  SPI interrupt masked. We change `CTL0.DSS` to 8 bits while the controller is
  disabled, then restore it, and drain RX before DMA may run again. The SDK
  object's `dataSize`, DMA word size and clock are left alone. A real change of
  pixel width still closes and reopens the SDK handle.
- **Why:** window setup dropped to 25 µs, or 4 µs for a continued band
  (`docs/benchmarks.md`).
- **Where:** `platform/cc35xx/st7789.c`. The SDK line references are in
  `docs/firmware.md` (F4 section).
- **Upgrade check:** the `IMASK`/`DMACR` state the driver leaves between jobs,
  and that it still doesn't flush RX per transaction.

## 4. Own deadline and bounded cancel (M1b/M1d)

- **SDK:** callback mode has no timeout. If no callback arrives, the caller
  waits forever. `SPIWFF3DMA_transferCancel` waits on channel state without a
  bound.
- **We do:** each job has a deadline computed from size and SPI clock. On
  expiry, `st7789_cancel()` masks the SPI interrupt, clears `DMACR`, ABORTs
  and INITs the TX channel with bounded polls, preserving JCTL. It waits for
  queued FIFO words to drain before disabling/resetting SPI1, clears SPI flags,
  the TX channel interrupt and NVIC pending bit, and releases its own job
  constraint on every exit. It re-enables SPI, reapplies HWCSN and checks idle.
  A failed poll latches the display; a stuck wire is forcibly reset and not
  reused. The RX channel and SDK lists are untouched. `CC35_LCD_DMA_SDK=1`
  retains M1b's two-channel cancel and active/completed-list detach unchanged.
  Counters and snapshots record each event (`LCD TIMEOUTS`, `LCD DMA STATUS`).
- **Why:** chip-limits #9. Before M1b, a lost completion hung the LVGL and
  console tasks.
- **Where:** `platform/cc35xx/st7789.c`, `st7789_dma_diag.c`;
  `docs/m1b-dma-timeout.md`.
- **Upgrade check:** channel ABORT/INIT, JCTL and FIFO reset semantics; for
  SDK A/B, `SPIWFF3DMA_Object.headPtr`, `tailPtr`, `completedTransfers`,
  `framesQueued`, `framesTransferred`, `transferSize` used by detach.

## 5. Host DMA priority (`PRIOCFG`)

- **SDK:** no API. Boot value `0x1f0f0f00` (bit 0 `PRIOEN` = 0, round robin).
- **We do:** `LCD DMA PRIO lcd` writes `HOST_DMA_TGT_BASE + 0x18`:
  priority on, the handle's TX channel first, at most 8 blocks.
  SysConfig assigns TX=CH0 and RX=CH1 (`ti_drivers_config.c`), so with boot
  `0x1f0f0f00` this is `0x08010001` (read back on board #2X in M1c). In the
  TX-only build with `CC35_XFLASH=1`, the second slot is flash RX CH5:
  `0x08050001`. With `CC35_XFLASH=0` or `CC35_LCD_DMA_SDK=1`, the second slot
  remains LCD RX CH1 (`0x08010001`). The channel comes from generated
  `SPI_config` HWAttrs, not a second register owner. Reserved bits are preserved.
  `off` restores the value captured at the first `st7789_open`.
- **Why:**
  - SDK path (`CC35_LCD_DMA_SDK=1`): chip-limits #9. With priority off, the
    LCD RX request starves behind the HIF channel (11), RX overflows and the
    SDK cancels the job. With priority on: 0 cancels in 120 s of 1 MB/s UDP,
    against 4 and a latch.
  - TX-only path: priority is not needed for correctness (0 timeouts with it
    off for 10 min at 1 MB/s UDP), but with it off the RTOS heap low-water
    mark fell to 46,896 B during that run, against 133,552 B with it on
    (fresh boot, same load) and 134,224 B on the SDK path. Upload rate was the
    same either way (685.7 vs 683.6 KB/s). The mechanism is not decomposed;
    the likely cause is HIF reads slowed by the LCD TX channel, so Wi-Fi RX
    data waits longer in heap buffers.
- **Status:** default since M1d. The first `st7789_open` captures the boot
  value and then writes the LCD value once; `LCD DMA PRIO off` restores the
  boot value at runtime.
- **Where:** `platform/cc35xx/st7789.c` (`st7789_dma_priority`),
  `st7789_dma_diag.c` (`st7789_dma_priority_value`).
  `st7789_dma_priority_second` is the host-tested slot policy. `LCD DMA PRIO`
  reports the actual register slots; `LCD DMA STATUS` adds a `LCD DMA SLOTS`
  line. Flash never rewrites PRIOCFG when opening or changing clock.
- **Upgrade check:** whether a new SDK or the wireless firmware writes
  `PRIOCFG` itself, and HIF throughput with the LCD channels ahead of it.

## 6. TX-only LCD DMA (in use, M1d)

**Problem.** In SPI controller mode RX has no flow control, so an RX DMA
channel that isn't served within one FIFO depth overflows. The TRM gives the
depth as 8 x 16-bit in one place and 32 x 8-bit in another; chip-limits #9
estimates about 1.6 µs at 40 MHz. The usual answer is to give SPI RX high DMA
priority, which is #5. For the LCD the received data has no value: MISO is
not connected. We only drain RX because the SDK driver needs it:

- `SPIWFF3DMA_transfer` always starts both channels and always enables the
  RXOVF interrupt (`SPIWFF3DMA.c:801-808`).
- `SPIWFF3DMA_hwiFxn` treats RXOVF as fatal and cancels the job
  (`:378-388`).
- A job completes only when the **RX** channel is done (`SPI_MIS_DMARX`,
  `:421`), not the TX channel.

**Workarounds that stay inside the SDK API don't work:**

| Idea | Result |
|---|---|
| `rxBuf = NULL` | RX DMA still runs, into the DTCM scratch (#1) |
| Mask `IMASK.RXOVF` after `SPI_transfer` | No cancel, but RX then misses bytes, never reaches its count, and the job never completes: the cancel becomes a timeout |
| Manual start (`SPIWFF3DMA_CMD_SET_MANUAL`) or partial return | Same RX-gated completion |
| Polled transfers | CPU-bound; ruins the 60-77% idle budget |

**The hardware allows it.** TRM 18.3.3: an RX overflow overwrites the shift
register but not the FIFO, and the controller keeps sending. `DMACR.RXEN` and
`DMACR.TXEN` are separate, and `IMASK` has a `DMATX` (TX DMA done) and an
`IDLE` (`STA.BUSY` low) event. When TX DMA starves, the controller simply stops
clocking until the FIFO refills; nothing fails. So a TX-only path:

1. Keeps `SPI_open`/`SPI_close` for pins, power dependency, clock, DSS,
   DMA word/FIFO configuration and HWI/SWI construction. After **every**
   successful open, redirects the HWI via
   `HwiP_setFunc((HwiP_Handle)&object->hwi, st7789_tx_hwi, 0)`.
   SDK 10.20.00.39's `SPIWFF3DMA_Object.hwi` is **`HwiP_Struct`**
   (`SPIWFF3DMA.h:899`). This is the only object field used in TX-only;
   no list, scratch, frame-count or SWI state is accessed. Close destructs
   the HWI directly, so no handler restoration is needed. Callback-mode open
   asserts a non-NULL callback; an unused no-op satisfies that contract.
2. `CC35_LCD_DMA_SDK=0` (default) starts pixels with
   `DMAWFF3_connectChannel(tx, txChannelEvtMux)` and
   `DMAWFF3_startTransaction(tx, source, TXDATA, bytes, true)`.
   `IMASK=DMATX`, `DMACR=TXEN`; RXOVF/DMARX stay masked and RXEN stays zero.
   `initDMA` at open already configured the channel's word size and FIFO
   destination; we do not reconfigure them. The burst flag stays **true**
   to match the SDK's successful transfer setup, despite driverlib's HIF-only
   warning (open item below). Source policy and 16,382/16,383-byte limits stay.
3. Holds one `PowerWFF3_DISALLOW_SLEEP` per live DMA job. HWI reads/clears
   MIS and accepts DMATX only with zero TX remaining bytes and a live job.
   It clears the channel interrupt/TXEN, releases the constraint, records
   completion, and gives the semaphore from ISR with `portYIELD_FROM_ISR`.
   All other events count as unexpected, retaining an OR of their bits;
   duplicate completions cannot release/post twice. No printf or SDK SWI.
4. DMATX frees the **source**, not the wire. `st7789_wait` consumes the
   semaphore and stages/submits the next chunk in task context without
   waiting for idle, resetting FIFOs, or toggling EN/HWCSN. FIFO draining
   overlaps consecutive chunks. Before DC edges, temporary command DSS
   changes, or close/reopen for width/HZ/init, the bounded `st7789_fifo_idle`
   drains RX and requires TFE && !BUSY. Commands clear RXOVF with other flags.
   The longest wait, including preemption and failed polls, is recorded in
   `idle_wait_max_us` using wrap-safe TIME1U deltas. No board timing yet.
5. Keeps M1b's deadline, masked semaphore recheck, snapshots, recovery/latch
   and explicit rearm. Cancel now touches only TX (#4).

`CC35_LCD_DMA_SDK=1` keeps the M1c pixel path, callback and 16 KB RX buffer
for A/B. The literal 0/1 build switch combines with `CC35_DMA_TRACE` and
`CC35_FLASH_RADIO_TEST`. `LCD DMA STATUS` begins with `path=txonly|sdk`.
TX-only reports jobs/completed/unexpected/unexpected_bits/idle_wait_max_us/
cancels; legacy SDK callback counters remain zero (`sdk_completed` names
the SDK completion count explicitly; failed/canceled/csn_deassert/other/short
retain their names). SDK `completed` retains its original meaning. Timeout
snapshots retain RX register values labeled `role=rx-unused` in TX-only.

**Benefit (board #2X, 2026-11-20):**

- The chip-limits #9 failure mode is gone, not just made unlikely. LCD
  starvation only stretches the wire time.
- It removes the 16 KB DMEM RX buffer (#1) and RX DMA traffic. The RX channel
  remains reserved/configured by SysConfig and SDK open, but no pixel job
  starts it. The RX writes also competed with LVGL for DMEM bandwidth.
- DMA priority (#5) no longer matters for correctness. It stays on anyway,
  because with it off the RTOS heap low-water mark dropped under UDP load (#5).

**Cost and risk:**

- Our own DMA/HWI code for the pixel path and single-channel recovery.
- It depends on the `SPIWFF3DMA_Object.hwi` field and the inline `DMAWFF3`
  API, which must be rechecked on SDK upgrades.
- It must follow the same memory rules: no 16-bit DMA from DTCM, at most
  16,383 bytes per job.
- **Check on the panel:** with `HWCSN`, a starved TX FIFO raises CS between
  bytes. This can already happen today (the TX channel also starves), but it
  wasn't checked on screen. The ST7789 should keep writing RAMWR data across
  CS gaps.

**Status:** in use since M1d (2026-11-20). Host tests in `tests/fw` drive the
real driver against fake registers. Board #2X results:

| Test | Result |
|---|---|
| `LCD RAW`, all three sources | wire 99.36-99.46% (F4: 98.9%) |
| 10 min LVGL + 1 MB/s UDP, priority off | 84,620 jobs, 0 timeouts, 0 cancels, 0 unexpected IRQs, `rx_failed=0` |
| 10 min LVGL + 1 MB/s UDP, priority on (fresh boot) | 79,391 jobs, 0 / 0 / 0 |
| 27 pack uploads (4.7 MB), priority off / on | 685.7 / 683.6 KB/s, 0 failures; SDK path with priority on: 658.5 KB/s |
| FR1 row 3: uploads + 2-pass flash stress | 0 timeouts; flash 0 errors (`docs/flash-radio.md`) |

`idle_wait_max_us` reached 29 ms under Wi-Fi load: the wait is a polled loop
in the LVGL task, so it includes preemption by higher-priority Wi-Fi tasks.
Nobody watched the panel during the load runs, so CS gaps from a starved TX
FIFO are still unverified on screen; the board's own counters showed no errors.

## 7. Wi-Fi HIF: CPU copy instead of secure uDMA for PSRAM

- **SDK:** `plat/hif.c` moves Wi-Fi frames between the wireless core and
  PSRAM staging through `XMEMWFF3_read`/`XMEMWFF3_write` (secure uDMA, with an
  interrupt-masked whole-cache flush and invalidate).
- **We do:** compile the SDK's `hif.c` from the SDK tree, unchanged, with
  `-DXMEMWFF3_read=wifi_xmem_read -DXMEMWFF3_write=wifi_xmem_write
  -DHIFRead=wifi_hif_read -DHIFWrite=wifi_hif_write` (makefile, `hif.c`
  rule).
  - `wifi_xmem.c` does a bounds-checked CPU `memcpy` for PSRAM only and
    rejects any other use.
  - `wifi_hif.c` supplies `HIFRead`/`HIFWrite` as thin wrappers that count
    and time each call (`WIFI HIF` stats).
  - We also compile the example's `network_terminal/adaptation/osi_dpl.c`.
- **Why:** doom #7 (secure-XMEM DMA under Wi-Fi). FR1 measured that the stock
  path stalls flash calls for up to 280 ms (chip-limits #8). The stock path
  remains as `CC35_WIFI_BOUNCE_CPU=0` for tests. With it, the console has
  been seen to hang (open item).
- **Where:** `firmware/cc35xx/makefile`, `platform/cc35xx/wifi_hif.c`,
  `wifi_xmem.c`.
- **Upgrade check:** `hif.c` still calls exactly those two XMEM functions,
  and the `HIFRead`/`HIFWrite` signatures haven't changed.

## 8. SDK logging and libc stdio stubs

- **SDK:** the Wi-Fi stack prints through `Report`/`syslog`, and libc stdio
  falls back to the debugger CIO backend.
- **We do:** `wifi_port.c` defines `Report`, `ReportWithTime`, `ReportNoLock`,
  `syslog`, `vsyslog`, `openlog` and `closelog` as no-ops that drop their
  arguments before any formatting. `stdio_cc35.c` defines
  `open`/`write`/`read`/`close`/`lseek`/`unlink`/`rename`/`getenv`/`HOSTexit`.
- **Why:** SDK diagnostics can contain keys and passwords. CIO blocks without
  a debugger.
- **Upgrade check:** new log entry points in the stack (a missing stub shows
  up as a link error or as CIO code in the map).

## 9. Whole D-cache flush only with interrupts masked

- **SDK:** `DCacheFlush()` (driverlib `dcache.h`) has no range variant and no
  documented interrupt rule.
- **We do:** one wrapper, `cc35_cache_flush()`, runs `DCacheFlush()` under
  `HwiP_disable()`. No raw calls remain.
- **Why:** chip-limits #3 (the board hung during upload and `RESET`).
- **Where:** `platform/cc35xx/bringup.c`.

## 10. Flash writes only at boot (NOINIT handoff + soft reset)

- **SDK:** `XMEMWFF3_erase/write` are available at any time.
- **We do:** `ASSET SAVE` (P2) stores a request in NOINIT RAM, soft-resets,
  and writes the flash store before the radio starts. A RAM header is flushed
  first.
- **Why:** doom #7 said flash writes with the radio up are unsafe. FR1 found
  no corruption (chip-limits #8), but each sector erase masks interrupts for
  26-48 ms (`XMEMWFF3.c:1321-1331`). M1d reran FR1 rows 3-4: uploads +
  stress are clean, but an erase overlapping A/V playback underruns the
  ~46 ms I2S ring and latches audio until `RESET`. Runtime writes are
  feasible only while audio is idle (W1 can rely on that); until then the
  boot-only policy stays.
- **Where:** `platform/cc35xx/asset_flash_store.c`, `asset_service.c`;
  `docs/flash-radio.md`.
- **Upgrade check:** erase-suspend support or a shorter masked section in
  `XMEMWFF3`.

## 11. I2S: keep the handle, bounded stop, latched failure

- **SDK:** `I2SWFF3` close spins without a timeout after an aborted drain
  (`I2SWFF3.c:167-169`). There is no documented peripheral reset.
- **We do:** keep the handle across same-rate starts, and close only when all
  four pointers read zero. Start and stop acknowledgements are bounded at
  250 ms. After three failed recoveries we latch `failed=1` and require
  `RESET`. The product rule is: never run I2S during a Wi-Fi join.
- **Why:** chip-limits #5 and #7.
- **Where:** `platform/cc35xx/audio_i2s.c`; `docs/audio.md`.
- **Stopped worker (CPU2 G4).** The retained handle can outlive the last
  callback. In `audio_i2s.c` the worker takes a FreeRTOS notification with
  `portMAX_DELAY` only after clocks, drain, recovery, playback and requests
  are idle. Requests publish state before giving, so a give just before the
  take still wakes the worker. Timed service keeps the progress watchdog
  and 50 ms drain bound. On upgrade, check `INCLUDE_vTaskSuspend`, task
  notifications and the 1 kHz tick. Repeat immediate restart, pause/resume,
  stalled drain and failed recovery tests.

## 12. Encoder: register-level GPT1 QDEC

- **SDK:** the timer driver has no quadrature decoder mode.
- **We do:** set up GPT1 QDEC registers directly, adapted from doom
  (reference chip-limits #14). The TRM guarantees the 256-sample filter only
  in capture mode, so QDEC filtering is unverified.
- **Where:** `platform/cc35xx/encoder.c`, built with `CC35_ENCODER=1`.

D9 uses the product's direct GPT capture path in `platform/cc35xx/fan.c`.
The path reads GPT1 period and pulse-width registers and acknowledges
sticky capture/target flags in a critical section so the sampler and console
share one capture history. The diagnostic uses the SDK `GPIO_read()`, whose
WFF3 implementation reads IOMUX `PADVAL` while GPT1 owns the mux. On an SDK
upgrade, check that behavior and compare the timer clock calculation in
`PWMTimerWFF3.c` with a GPIO18 scope reading and `FAN CHECK`.

## 13. Linker app-slot size

- **SDK/Toolbox:** the generated `ti_build_linker.cmd.toolbox` keeps
  `FLASH_SIZE = 0x2fb000` even when the vendor storage reservation moves the
  app slot.
- **We do:** constrain FLASH + FLASH_INT_VEC to `0x1bb000` in
  `cc35xx_freertos.cmd`. `tools/fw_audit.py` checks the result against the
  generated flash map.
- **Why:** chip-limits #4.
- **O1b OTA variant:** shrinking BL2/WSOC updates the physical C map, Toolbox
  discovery data and `mem_cfg_extra.txt`, while `FLASH_SIZE` remains
  `0x111000`, TI's default OTA slot. The lite linker takes the generated
  vendor app payload size plus two 4 KiB GPE sectors. The lite audit checks
  the sector layout against the boot image and the linked window. On upgrade,
  check whether the linker macro tracks both custom TI slot sizing and
  vendor storage.

## 14. Build-time SysConfig additions

- **We do:** `configure-wifi.ps1` appends network_terminal's RTOS settings
  (time slicing, timer task priority 9, a 320 KiB heap) and
  `CryptoKeyKeyStore_PSA` to a copy of `spi_screen.syscfg` under `build/`.
  O1b appends OTA slot sizing, a major-zero vendor version and a 288 KiB
  RTOS heap for the lite build. Both product and lite signing now call the
  installed Toolbox with `--temp_dir` and redirect native scratch into the
  worktree. The UART2 RX ring is raised from 256 B to 8 KiB.
- **Upgrade check:** the module and option names in the new SysConfig
  metadata.

## 15. SPI0 reset guard for the second SPI bus (X1)

- **SDK:** `SPIWFF3DMA_flushFifos` (`SPIWFF3DMA.c:1180-1192`) disables the
  requested instance but always resets **SPI0_BASE** (`SPIWFF3DMA.c:1188-1190`;
  the disable on line 1185 correctly uses `hwAttrs->baseAddr`). `initHw`
  (line 1203, every `SPI_open`) and the RXOVF cancel in `hwiFxn` (line 404)
  call it, even for SPI1. `SPI_close` does not. The TRM requires reset only while
  idle; a mid-read reset loses SPI0 FIFO data. The SDK tree stays read-only.
- **We do:** `spi0_guard.{c,h}` provides one static RTOS mutex. LCD open/close
  takes it; xflash holds it for every complete GPIO-CS window and its own
  reopen. A separate flash mutex serializes whole operations (including WIP),
  but each status poll releases the reset guard. Erases therefore never hold
  the LCD behind their long busy delay. No ISR takes a mutex. The default
  TX-only LCD path has no SDK RXOVF cancel; its own reset already targets SPI1.
  Eight-bit blocking SDK jobs send command/address/dummy then data with CS
  held low. Errors/cancels count as failed attempts; reads deselect and retry
  once from the original address, then return an error. Small command and
  ID/status bytes CPU-stage through internal arrays when the caller's stack
  is in PSRAM (Wi-Fi console task); payload reads use internal RAM or the
  4 KiB CPU bounce path. The SDK timeout is converted from 250 ms to ClockP
  ticks using `ClockP_getSystemTickPeriod()`.
  Erases/programs are not retried. Clock/probe reopen uses the same guard.
- **LED strip.** With `CC35_LED=1`, the task in `platform/cc35xx/led_strip.c` uses
  the same guard around SPI0 open, transfer and failure close. This build
  excludes external flash and the SDK LCD ISR cancellation path. A reset
  mid-frame can latch wrong colors. On an SDK upgrade, recheck the reset
  target, the 8-bit transfer DMA threshold, the clock divider and gapless
  mode 1 output with [LED RUN](led-poc.md) during LCD activity.
- **Where:** `platform/cc35xx/spi0_guard.c`, `st7789.c` (`st7789_open`),
  `xflash.c` (`xflash_transaction`, `xflash_read_locked`, `xflash_wait`).
- **Cost:** flash transaction/reopen serialization with LCD reopen, a mutex,
  counters and a possible second read. `XF STATUS` reports guard waits/max us,
  retries, failed attempts and timeouts; no transfer-path logging.
- **Remaining SDK A/B risk:** `CC35_LCD_DMA_SDK=1` retains its ISR RXOVF
  cancel. It cannot wait on this task mutex and can still reset SPI0 during
  a flash read. The read retry is bounded at one but cannot detect corruption
  if the SDK reports completion. Keep A/B priority on and verify patterns;
  the coexistence proof is for the default TX-only build. SDK's short polled
  transfers and DMA cancel still contain unbounded internal loops; X1 bounds
  WIP and sets a 250 ms blocking transfer deadline, not a replacement SDK
  cancellation driver. This is an existing SDK fault-recovery limitation,
  not a demonstrated hardware failure in X1.
- **Status/evidence:** board pending. Host tests run production flash code
  with fake SDK calls to check absent probe, eight-bit memory policy, job
  splitting, one read retry, page splitting, and guard release while WIP
  delays/timeouts execute. SysConfig generated SPI0 at GPIO27/29/28 and GPIO
  CS26 with DMA4/5. No electrical/performance claim yet.
- **Upgrade check:** replace/remove the coordination only after verifying
  `flushFifos` uses `hwAttrs->baseAddr`, reset/close/cancel call sites, threshold
  polling and timeout units, RXOVF handling, Three Pin CS mux behaviour and
  completion semantics. Recheck priority and rerun both-bus tests under HIF.

## Open items (not yet worked around)

- When the SDK cancels a job, its FAILED callback arrives after our 20 ms
  deadline. The SWI latency wasn't measured (`docs/m1c-dma-abort.md`).
- With the stock HIF variant (`CC35_WIFI_BOUNCE_CPU=0`) the console can hang.
- lwIP `pbuf_used` statistics underflow under load.
- The SDK starts both SPI channels with `remainingBytesBurst=true`, which
  driverlib documents as HIF-only (`dma.h:244-258`). M1d deliberately keeps
  `true` for TX-only too. Its effect is unknown; verify with TI/on the board
  before changing it (LCD blocks are one word; jobs contain whole words).

## 16. Standalone SIV OTA adaptations

- **FWU component scope.** SDK 10.20.00.39 `psa_fwu.c:1182` opens and
  reconciles all slot types on init, including flash state writes from the
  helpers at lines 358, 372, and 542. `firmware/siv_demo/prepare_build.py`
  adapts the standalone copy to the two vendor image slots. Initialization
  only reads flash. Scalar image mutations require an inactive, non-primary
  slot. During a trial, the adapter recognizes the previous primary from
  its valid manifest and an erased or already committed trailer. After
  commit, the adapter exposes the old primary as inactive FAILED, so
  clean and start work in either physical slot. Reconciliation on ordinary
  boot recognizes the selected valid image with a persisted commit marker.
  The adapter checks XMEM opens and propagates trailer write failures. A
  partially started slot can be erased if cancel fails. Build
  the SDK FWU and OTFDE source directly, replacing OSI memory aliases with
  libc equivalents. No Wi-Fi archives are needed. On upgrade, check SDK
  component filtering, initial/trial/committed states, both directions of
  the logical slot swap, XMEM offset calculations and returned errors.
- **FWU accept.** `psa_fwu_accept` sets `OTA_COMMIT_AND_PROTECT_BIT`
  (`psa_fwu.c:1273–1295`). `psa_fwu_request_reboot` forwards that request to
  BL2 via scratchpad (`psa_fwu.c:1154–1177`). The SDK OTP guide
  `getting_started/otp_fuses.rst.txt:211–220` describes fuse programming when
  the major increases. The app requires an explicit ACCEPT while a vendor
  trial is running, a recognized previous primary of the same major, and no
  pending reboot. The generated reboot adapter forwards only vendor
  validate or commit-and-protect, with BL2, WSOC and vendor BL3 fields
  zero. It persists the TRIAL and RESET_COMMIT trailer bits together only
  when requesting the stock commit reboot. REJECT is kept in RAM until the
  stock reset rolls the trial back. Build and flash audits check generated
  ActionReq rollback flags and the prebuilt Toolbox fuse-update policy.
  On upgrade, retrace scratchpad fields, commit trailer interpretation,
  and both directions of slot reuse, then repeat the board's read-only
  before/after fuse comparison. See [the SIV2 slot trace](siv-ota.md#slot-trace-from-the-generated-source).
- **CMAC segmented cleanup.** SDK `AESCMACXXF3.c:1266,1452–1465,2107–2156`
  clears the segmented marker after an update and skips asset cleanup when
  the operation type is segmented, even on cancellation. The generated
  standalone copy preserves the marker during `addData`, takes the HSM
  resource for cancellation cleanup, and propagates deletion failures.
  The wrapper uses one-step for empty CMAC and separates a multi-block
  final tail into one add and one finalize call. CTR uses the stock driver,
  including its zero-input finalize, and caches short keystream locally. The
  wrapper reacquires and releases the HSM lock after CTR final/cancel to
  clear the SDK mailbox token buffers that can contain key material
  (`HSMXXF3.c:1561–1616,3023–3035`).
  On upgrade, re-run A.1/A.2, one-byte streaming, interleave and abort KATs
  and inspect repeated operation asset counts before dropping the fixes.
  The opt-in Wi-Fi verifier uses the same `cmac()` source transformation
  through `firmware/cc35xx/prepare-siv-ota.py`, retaining SDK key-storage
  support for Wi-Fi. The opt-in generated SysConfig adds one CMAC and one
  CTR instance. The product linker places both instances and the SDK HSM
  mailbox in DMEM. On upgrade, repeat the SIV2 negative cases, Wi-Fi join,
  and verification during audio and display use.
- **SIV2 record buffers (CPU2 G5).** The CTR wrapper copies back from
  scratch when input and output alias. To avoid this copy,
  `firmware/siv_demo/siv_hsm.c` lends its aligned DMEM output to
  `core/siv_update.c` through synchronous authentication and consumption.
  The SDK zero-input CTR finalize call uses separate scratch.
  `core/siv.c` sends a contiguous 4,080-byte CMAC prefix for an aligned
  4 KiB record. The last block and full tag check still gate FWU. Wipe the
  plaintext before cancellation and keep token cleanup and HSM locking.
  On upgrade, verify segmented lengths, finalization scratch, synchronous
  FWU consumption and cancellation. Repeat short-tail, tamper, abort/retry
  and concurrent A/V verification on the board.

## 17. I2S together with the HSM (optional, unverified)

Not a confirmed limit. Listed until a board test confirms or rules it out;
no code depends on it.

- **SDK:** the CC35xx SDK contains the comment "Due to errata SYS_211, get HSM
  lock to avoid AHB bus master transactions. For now, there is no protection
  against I2S, so I2S must not be used at the same time as the HSM."
  - In code built for CC35xx: `aescmac/AESCMACXXF3.c:1878` (its `#if` names
    CC35XX), `sha2/SHA2XXF3HSM.c:576,1675` and `sha3/SHA3XXF3HSM.c:577,1693`
    (no family `#if`).
  - Similar text in `cryptoutils/hsm/HSMXXF3.c:1353,1485` is CC27xx/CC23x1
    only.
  - The lock (`CommonResourceXXF3`) is compiled for CC35xx, but in this SDK
    only the HSM-based drivers take it. `I2SWFF3.c` mentions neither the HSM
    nor the lock, so nothing in software keeps the two apart.
- **For a real limit:** the files target CC35xx; I2S and the HSM are both bus
  initiators and share an interconnect ID group ("I2S/HSM", TRM SWRU626
  `ERRSTA2`).
- **Against:** SYS_211 is a CC274xx advisory (SWRZ161C) about CAN and APU
  traffic. The CC35xxE errata (SWRZ167, December 2025, initial release) has no
  such entry.
- **Relation to the Wi-Fi join wedge (chip-limits #7): weak.** The normal
  image links the HSM drivers, but the WPA2-PSK path looks like software
  crypto: PBKDF2 on mbedTLS SHA-1, key unwrap through mbedTLS key wrap, and
  `os_get_random` uses `rand()` (`osi_common.c:88-98`). HSM users in
  `crypto_mbedtls.c` are `crypto_psa_get_random` (elliptic-curve code, so
  WPA3) and `aes_encrypt_init` (1246). Their use in our join, and HSM use by
  the radio core, weren't traced. CPU starvation stays the leading
  explanation for #7.
- **We do:** build the optional `CC35_HSM_I2S_TEST=1` I2S1 board test. It
  uses the SDK's CMAC, CTR, SHA2 and RNG polling drivers with public data,
  plus CPU-only and LCD DMA controls. The generated SDK copies in `build/fw`
  capture raw I2S flags before the ISR clears them and count HSM mailbox
  responses before the drivers consume them. Bounded direct mailbox waits
  cover the SDK boot path, which can poll with interrupts masked. Timeouts
  quarantine the test's buffers and HSM access until device reset.
- **Would affect if real:** audio during a firmware update (SIV) or TLS, and
  any Wi-Fi security step that uses the HSM.
- **Test to close it (board pending):** run `HSMI2S SUITE 60` with the radio
  stopped. Compare confirmed samples, underruns, recoveries, raw I2S flags,
  the terminal audio latch and checked HSM results. The suite includes a
  CPU duty control and repeats CPU and mixed HSM activity with LCD DMA.
  See [I2S1 board handoff](tasks/I2S1-board-handoff.md).
- **Upgrade check:** whether a new SDK or a CC35xx errata revision drops,
  keeps or explains SYS_211. Check the generated adapter against any change
  to boot mailbox waits, polled result handling and I2S interrupt handling.
  Ask TI if the board test shows a fault.
- **Where:** `platform/cc35xx/hsm_i2s_test.c`,
  `firmware/cc35xx/prepare-hsm-i2s.py`, and chip-limits #11.

## 18. Wi-Fi `os_get_random` uses `rand()` (low priority)

- **SDK:** `ti/drivers/net/wifi/wifi_host_driver/utils/osi_common.c:88-98`
  fills the buffer from `rand()`, which isn't a cryptographic generator.
  hostap's `random_get_bytes` maps to it (`hostap/src/crypto/random.h:16`).
  Our image links `rand` and has no `srand` symbol, so the sequence should
  restart identically after every reset (not checked on the board).
- **Used for:** the WPA client nonce (`rsn_supp/wpa.c:769`), a WPA3
  intermediate value (`common/dragonfly.c:121`) and a Diffie-Hellman private
  key (`crypto_mbedtls.c:2458`; whether our join modes ever run it wasn't
  traced).
- **Not affected:** WPA3 (SAE) values drawn through `crypto_bignum_rand`,
  which takes its random numbers from the HSM (`crypto_mbedtls.c:2099-2109`).
- **Why low priority:** the WPA client nonce is sent in the clear and needs to
  be unique rather than secret, and the session key also mixes in the access
  point's fresh nonce and the passphrase-derived key. Raise the priority
  before using DPP, OWE or EAP methods that need secret random values here.
- **We do:** nothing. A fix would replace `os_get_random` with an HSM-backed
  version at link time, as #7 and #8 replace other SDK calls.
- **Upgrade check:** whether a new SDK implements `os_get_random` with the HSM.
- **Where:** nowhere in our code.

## 19. Toolbox programming leaves stale slots when the flash layout changes (board-confirmed)

- **SDK behaviour:** Toolbox `programming` writes only the images in `tool_settings.json` (primary TBL, WSOC, vendor image, boot sector). It doesn't erase the slot-2 regions an OTA layout declares. The non-OTA product layout puts the **primary WSOC at `0x068FFC`**. The OTA layout (TI's default, `memory.ota = true`) declares the **secondary BL2 (TBL) slot at `0x068FFC`**, the secondary WSOC at `0x140FFC` and vendor slot 2 at `0x2EEFFC` (decoded from both `boot_sector_image.bin` files, 2026-11-27).
- **Effect:** after the product image, a plainly flashed OTA image never reaches `main` (DTCM breadcrumbs untouched, while the same breadcrumbs survive a debug restart after a working run). Presumably the boot chain takes the old WSOC container at `0x068FFC` for a second BL2. A debug start (`programming_and_debug`) loads TI's debug image instead and runs the app, which hid the problem on board day 1.
- **We do:** run `simplelink-wifi-toolbox.exe programmer -i XDS110 -param1 LS4205DO full_flash_erase --flash_type IS25WJ032F --activation_type sdk_example_key --psram_type STACKED_PSRAM_AP_8M` once before the first flash after a layout change. Add `--enable_ota` when switching to the SIV demo layout. After an erase with that flag, demo versions 0.0.3.0, 0.1.0.0 and 0.2.0.0 boot plainly. The erase touches no fuses and all rollback counters still read 0.
- **Upgrade check:** whether a later Toolbox erases undeclared slots on `programming`, or warns about a layout change.
- **Where:** `docs/tasks/SIV2-board-handoff.md` step 1; results in `docs/board-day1-results.md` (day 2).

## 20. BL2 refuses vendor images with major version ≠ 0 (rollback off, fuses 0)

- **SDK behaviour:** with `vendor_image_rollback_enabled = false` and all rollback fuses at 0, an image with version 1.0.0.0 doesn't boot, even on freshly erased flash, and its `-Debug` flash is never acknowledged. 0.x.y.z images built from the same source boot. TI says the vendor image major version drives the vendor rollback fuse (`otp_fuses.rst.txt`, "Fuses For Rollback Protection"). Why major 1 is refused with rollback off isn't documented. The generated `flash_disc_param_ext_mem.json` holds `main_code_region_vendor_image_major = 0` (meaning unknown).
- **We do:** the SIV demo stays at major 0 (0.1.0.0 → 0.2.0.0 …). `get_fuse_data` after the 1.0.0.0 attempt still shows every rollback counter at 0 (`build/siv/fuses-after-1.0.0.0.txt`).
- **Cost:** a product major-version bump needs TI's answer first. The SIV same-major accept test is unaffected.
- **Upgrade check:** ask TI what BL2 compares the major against when rollback protection is off.

## 21. UART2 timeouts are ClockP ticks of 1 µs, not RTOS ticks

- **SDK behaviour:** `UART2_readTimeout()` takes ClockP ticks. On this SDK `ClockP_getSystemTickPeriod()` returns 1 (µs) while the FreeRTOS tick is 1 ms. Measured on the board: `vTaskDelay(1000)` took 999 ms, and a `UART2_readTimeout(..., 1000)` returned `UART2_STATUS_ETIMEOUT` after 1.02 ms.
- **Effect:** the SIV demo passed `pdMS_TO_TICKS()` values, so every UART wait was 1,000× too short (15 s first-frame wait = 15 ms). `SIV UPDATE` failed on frame 0 with `reason=timeout`.
- **We do:** `siv_app_read()` takes milliseconds and converts them with `ClockP_getSystemTickPeriod()` (`firmware/siv_demo/app/siv_app.c`). The product console uses non-blocking reads and isn't affected. Any new blocking UART2 or SemaphoreP timeout must use ClockP ticks.
- **Upgrade check:** `ClockP_getSystemTickPeriod()` after an SDK update.
- **Product polling (CPU2 G7).** Even an empty nonblocking read can stop
  and restart RX DMA in `UART2.c` and `UART2WFF3.c`. After four misses,
  `firmware/cc35xx/app/main_app.c` waits ten RTOS ticks between reads.
  `platform/cc35xx/asset_service.c` lets HTTP work end this wait early.
  At 4 Mbaud 8N1 the 8,192-byte ring fills in 20.48 ms. Ten ticks admit
  4,000 bytes, leaving 10.48 ms of scheduling margin from empty. Bulk data
  starts after READY and uses its own fast reader. On upgrade, check tick
  rate, ring size, nonblocking RX handling and a full 4 Mbaud pack load.

## 22. Lite Wi-Fi profile writes during boot

- **SDK behaviour:** the product's `wifi_files.c` presents absent profile
  records to the SDK and discards profile writes. The flash driver masks
  interrupts for sector erase, which can stall the radio and I2S service.
- **We do:** O1b uses two vendor-specific sectors for a single console-managed
  profile. `WIFI SAVE` and `WIFI FORGET` stage a 124-byte CRC-checked request
  in retained DMEM. `ota_lite_profile.c` consumes it at reboot and calls
  `XMEMWFF3_erase/write/read` before Wi-Fi can start. The newer valid record
  wins and a save leaves the previously valid sector available if interrupted.
- **Cost:** save and forget reboot the app. The profile stores the passphrase
  with a CRC and uses the bench-only example-key configuration.
- **Upgrade check:** confirm XMEM address conversion and erase timing, then
  check whether TI offers a profile backend with interrupt-friendly erases.
## 23. lwIP close can reset a connection with an unread request body

- **SDK behaviour:** SDK lwIP `src/core/tcp.c:352-363` can RST an
  established connection when the application closes with unread data.
  This can discard a response to a busy request or a rejected header
  while the client is still sending.
- **We do:** the opt-in HTTP adapter queues the reply and calls
  `lwip_shutdown(SHUT_WR)` before full close, allowing the FIN to follow
  the response through the transmit queue. The worker and the acceptor
  use `web_close_reply()` in `platform/cc35xx/web.c`.
- **Upgrade check:** exercise early 409/413 and mid-upload tag failures
  with a sender that keeps writing until it sees the response.

## 24. Lite Wi-Fi FWU and Toolbox working directory

- The combined lite/SIV build applies the same vendor-only PSA FWU
  transformation as the demo in #16. `firmware/cc35xx/prepare-siv-ota.py`
  emits `ota_sdk/psa_fwu.c`. The combined makefile sources that object
  directly and omits stock `FWU.a`. Wi-Fi's platform archive still provides
  the OTFDE driver. The lite audit checks the linked objects and generated
  vendor-only accept, reset and rollback policy.
- In SDK 10.20.00.39 the erase runs in `psa_fwu_clean`, called as needed
  before `psa_fwu_start` and on interrupted updates. The sector erase's
  interrupt mask can outlast the audio ring. The OTA adapter pauses the
  I2S task through its bounded drain path during these operations and
  primes it at the last completed position afterward. On upgrade,
  recheck the PSA erase and write paths and measure the longest IRQ gap
  alongside the board's audio counters.
- Toolbox 4.3.23 can resolve repo-relative image paths against its runtime
  directory when programming. `tools/toolbox_settings.py` resolves those
  paths for both firmware bundles after signing. The build and lite flash
  scripts use the worktree's `build/fw/toolbox-runtime`, which keeps
  writable logs and extraction files out of the installed Toolbox.
  On upgrade, run both dry runs and check that image settings are absolute
  and that both operations use the staged runtime.

## 25. SysConfig output timestamps and incremental builds

- SysConfig 1.28 rewrites its outputs each time it runs. The product and lite
  makefile asks it to generate into a temporary sibling directory.
  `tools/fw_build_files.py` publishes changed files and removes outputs that
  SysConfig no longer emits. Stable headers, options and linker inputs retain
  their timestamps so unchanged objects and images can be reused.
- On upgrade, build twice with the same flags and confirm the second build
  compiles zero objects and leaves the ELF timestamp unchanged. Check the
  generated files for paths that refer to the temporary output directory.

## 26. VP1 memory prefetch and host DMA header probe

- SDK 10.20.00.39 `driverlib/xip.c` exposes a non-secure bank selector
  in `XIPStartUDMATransaction`. The SDK flash/XMEM callers use the secure
  bank. `video_prefetch.c` uses the NS selector in external-to-internal
  memory mode and adds completion and abort checks. Only the console
  owns NS jobs. It saves and restores NS job configuration after
  quiescence and leaves the secure bank to the SDK. The shared engine
  can delay a job, so the player uses bounded waits and CPU fallback.
  The retained-pack commit in `asset_player.c` already publishes cached
  bytes through interrupt-masked `cc35_cache_flush()`.
  On upgrade, check word-count units, status/clear semantics, the NS
  firewall and the SDK channel selectors. Exercise OTA while playing
  and verify the fallback and quarantine counters.
- `SPIWFF3DMA` configures 8- or 16-bit jobs against `TXDATA`. The
  diagnostic in `st7789.c` borrows its idle TX DMA channel for a single
  32-bit write to `TXFHDR32`. It saves the DMA control registers, masks
  the SPI interrupt while polling the probe, and restores the original
  SPI width, header control, interrupt mask and DMA configuration.
  On upgrade, recheck `DMAWFF3_configureChannel`, completion/error bits
  and restore both the TX-only and SDK SPI paths with a normal LCD draw
  after the probe.

## FE1. XMEM sector hook and direct RAM I2S vector

- **SDK behavior.** `XMEMWFF3.c:1319–1339` keeps the FreeRTOS BASEPRI mask
  active across each sector. The stock I2S vector runs through HwiP, an
  XIP SDK handler, and callbacks that use RTOS services. Software I2S
  transactions larger than the hardware limit get split into DMA blocks.
- **What we do.** In modes 1 and 2, the build generator
  changes a build-local XMEM copy at the sector call site. The post-restore
  notification runs after XIP and PSRAM are accessible, preserving the XMEM
  mutex and range checks. Mode 2 replaces the runtime I2S vector with a
  call-free CRAM handler after SDK open. The wrapper temporarily raises
  that vector to priority 0 inside the existing mask. I2SWFF3 still owns the
  clock, power and two-pointer startup sequence.
  FE1b records the live isolation failures and register values before the
  erase. When I2S cannot be promoted, PRIMASK stays set until XIP is restored
  so a priority-0 interrupt cannot fetch a flash handler during STIG.
  FE1c temporarily moves the SDK's enabled priority-0 RTC wake IRQ (IRQ 49)
  to priority 1 while checking isolation and erasing one sector. Both NVIC
  priorities are restored under PRIMASK after the SDK erase returns. The
  wrapper leaves the RTC peripheral, NVIC enable and pending state alone.
  [Generator](../firmware/cc35xx/prepare-erase-audio.py) · [Wrapper](../platform/cc35xx/audio_erase.c)
- **Why.** Keep the DMA fed with predecoded DMEM PCM while the erase prevents
  XIP and PSRAM access. `Power_init` enables the RTC for WFI wakeup without
  installing an ISR. Its default vector points to an XIP spin handler. The
  temporary priority change defers any pending RTC IRQ by at most the
  remainder of one sector window (about 32 ms measured on the 4 MB part).
  The running erase and the SDK's idle sleep policy execute in separate
  windows, and the policy disarms and clears its compare before unmasking.
- **Upgrade check.** Match the generator's exact sector boundary, re-audit
  the linked handler and stack locations, and recheck I2S pointer ownership,
  IRQ acknowledgement, the FreeRTOS priority mask and STIG stack switching.
  Recheck `PowerWFF3.c:199–230` and `PowerWFF3_freertos.c:367–396` for RTC
  registration, priority assignment and wake-event cleanup changes.
  Verify the erase routine still makes progress with PRIMASK held and that
  XIP is available before restoring it.
  Repeat the short audio comparison on both flash layouts. See [FE1](erase-audio.md).

## 27. 16 MB W25Q12PW OTA map for the full product (O1c)

- **Toolbox/SDK behaviour.** For the 16 MB OTA map `Mem_cfg` computes the two vendor slots from the free flash
  (6,588 KB of app payload each with the 1,280 KB asset store and 128 KB NVS, capped at 8 MB). The generated
  `ti_build_linker.cmd.toolbox` still reports `FLASH_SIZE = 0x6a2000`, 200 KB above the real slot, as it does for
  the 4 MB maps (#13). Setting the flash type resets the sizes of the protected-storage section, so the product
  sizes must be set after it.
- **We do.**
  - `configure-wifi.ps1 -Mb16Build` appends `flash_device_type = "W25Q12PW"`, `flash_device_size = 16`,
    `ota = true`, NVS 128 KB, vendor-specific 1,280 KB and the vendor version to the generated syscfg copy. BL2
    and WSOC keep TI's 400/450 KB defaults.
  - The linker takes the app payload size from `mem_cfg_extra.txt` plus two GPE sectors (`CC35_FLASH16_VENDOR_KIB`,
    like the lite image), and the C code gets the same number as `CC35_OTA_SLOT_KB` for its HTTP size limits.
  - The product links the lite image's FWU adapter (`prepare-siv-ota.py --install`: vendor-only accept/reboot,
    generated `psa_fwu.c`, `siv_fwu.c`) and omits the stock `FWU.a` (#16, #24).
  - `tools/mb16_layout.py` derives the whole map from the `Mem_cfg` rules; `fw_audit.py --mb16` compares it with
    every symbol of the generated `ti_flash_map_config.c` and checks that no vendor slot overlaps the store, NVS,
    keys or the TI images.
  - `scripts/flash-16mb.ps1` passes `--flash_type W25Q12PW` to `full_flash_erase` and `--erase_timeout 300` to
    `programming` (the TI bootloader clears a larger map than the 110 s default was sized for), using the staged
    Toolbox only.
- **Upgrade check.** Re-run `python -B tools/mb16_layout.py` and the 16 MB build: the audit fails if a Toolbox
  update changes the slot rule, the 8 MB cap or the GPE sizes. Check whether `FLASH_SIZE` tracks the slot yet, and
  whether `programming` erases the undeclared slot-2 regions after a layout change (#19).

## 28. FreeRTOS task registry and POSIX cleanup (GUI4b)

- **SDK behaviour.** In SDK 10.20.00.39, SysConfig defines the TI build's
  `traceTASK_DELETE` as `PTLS_taskDeleteHook`. FreeRTOS 10.5.1 invokes it
  inside the delete critical section, before freeing the TCB. A self-deleted
  task stays in the kernel's count and termination list until Idle reclaims it.
  `uxTaskGetSystemState` always scans stack high-water marks.
- **What we do.** The existing `traceTASK_CREATE` fills the registry.
  For task-log builds, `platform/cc35xx/idle.h` loads the generated config
  first and chains the delete hook so it clears the registry entry before
  calling `PTLS_taskDeleteHook`. The stream walks registered handles with
  `vTaskGetInfo(..., pdFALSE, eInvalid)` and checks the kernel's count within
  the same scheduler suspension. On mismatch, `sys_stats.c` takes a full
  snapshot and filters out tasks waiting for deletion.
- **Why.** The logger can sample thread run time during playback without
  scanning every stack or keeping a handle after deletion.
- **Upgrade check.** Verify the generated POSIX hook and trace-facility
  setting, the timing of the create/delete hooks and the semantics of
  self-deletion in the single-core kernel. Check `tasklog_fallbacks` during
  task churn and compare the two snapshot modes with `tools/telemetry_cost.py`.

## 29. Integer console formatting in the 4 MB product (GAP1)

- **Runtime behaviour.** TI Clang 4.0.4 LTS links the full `__TI_printfi`
  formatter by default, including floating-point conversions used only by the
  optional LVGL profiler in this app.
- **What we do.** `firmware/cc35xx/makefile` maps that symbol to the TI-supplied
  `__TI_printfi_nofloat` for the 4 MB product without SIV, demos or `LV_PROF`.
  The standard integer formats, including `%llu`, keep the same behaviour.
- **Why.** The default product uses fixed-point console fields, and omitting
  the unused conversions leaves room for the new telemetry within the 64 KiB
  signed-slot headroom floor.
- **Upgrade check.** Check the linked formatter and slot budget in the default
  map. Recheck the product's linked format strings after an SDK upgrade or
  when adding console fields that use C floating-point conversions.

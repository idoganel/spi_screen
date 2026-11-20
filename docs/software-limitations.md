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
- Add an entry whenever a task bypasses or works around SDK behaviour. A
  proposed workaround goes under "Proposed" until it is on the board.

## Summary

| # | Area | SDK piece | What we do | Status |
|---|---|---|---|---|
| 1 | LCD SPI | `SPIWFF3DMA` RX path | Explicit 16 KB DMEM RX buffer instead of the driver's DTCM scratch | in use |
| 2 | LCD SPI | `SPIWFF3DMA` chip select | Set `CTL0.HWCSN` directly (continuous CS) | in use |
| 3 | LCD SPI | `SPI_transfer` for commands | Polled FIFO writes with a temporary `DSS` change | in use (F4) |
| 4 | LCD SPI | transfer completion / cancel | Own deadline and bounded cancel (`st7789_cancel`) | in use (M1b) |
| 5 | Host DMA | `PRIOCFG` (no SDK API) | Direct register write: LCD channels first | runtime command (M1c); default in M1d |
| 6 | LCD SPI | RX overflow treated as fatal | **TX-only LCD DMA, bypassing `SPIWFF3DMA` for pixels** | proposed |
| 7 | Wi-Fi HIF | `hif.c` + `XMEMWFF3` PSRAM access | Compile SDK `hif.c` with renamed calls; CPU copy instead of secure uDMA | in use |
| 8 | Wi-Fi logs / libc | `Report`, `syslog`, CIO stdio | Stubs that discard output | in use |
| 9 | Cache | `DCacheFlush()` | Only through `cc35_cache_flush()` with interrupts masked | in use |
| 10 | Flash store | `XMEMWFF3` writes with the radio up | Boot-only writes via NOINIT handoff + soft reset | in use; may relax after M1d |
| 11 | I2S | `I2S_close` / stop | Keep the handle; bounded stop; latch a failed state | in use |
| 12 | Encoder | SDK timer driver (no QDEC) | Register-level GPT1 QDEC | in use (opt-in build) |
| 13 | Linker | Toolbox `FLASH_SIZE` | Fixed app-slot size in our linker file | in use |
| 14 | SysConfig | network_terminal settings | Appended at build time by `configure-wifi.ps1` | in use |

## 1. Explicit RX buffer instead of the SDK's DTCM scratch

- **SDK:** SPI is always full duplex. With `rxBuf = NULL`, `SPIWFF3DMA` still
  runs the RX DMA channel, into the 2-byte `object->rxScratchBuf` with FIFO
  (non-incrementing) destination mode (`SPIWFF3DMA.c:1093-1116`). The
  generated driver object lives in DTCM.
- **We do:** pass `rxBuf = st7789_rx`, a 16 KB buffer in DMEM
  (`.internalRAM.bss.lcd`).
- **Why:** 16-bit SPI DMA to or from DTCM is broken (doom #3, our #1). The
  scratch would be a DTCM DMA target in the 16-bit pixel modes.
- **Cost:** 16,384 B of DMEM that only receives junk from a MISO pin that is
  not connected, plus one DMA write per byte sent.
- **Where:** `platform/cc35xx/st7789.c` (`st7789_rx`, `st7789_start`).
- **Upgrade check:** where the RX scratch lives and whether NULL `rxBuf` still
  starts RX DMA. #6 would remove this buffer.

## 2. Continuous chip select (`HWCSN`)

- **SDK:** leaves the default CS behaviour, which toggles CS per word and
  leaves gaps on the wire.
- **We do:** `st7789_continuous_cs()` sets `SPI_CTL0.HWCSN` with the
  controller disabled. CS then stays low until the TX FIFO is empty
  (TRM 18.3.6).
- **Where:** `platform/cc35xx/st7789.c`.
- **Upgrade check:** whether `SPIWFF3DMA_initHw`/`configSPI` rewrites
  `CTL0` on open, reopen or recovery (we reapply it before each job).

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

## 4. Own deadline and bounded cancel (M1b)

- **SDK:** callback mode has no timeout. If no callback arrives, the caller
  waits forever. `SPIWFF3DMA_transferCancel` waits on channel state without a
  bound.
- **We do:** each job has a deadline computed from size and SPI clock. On
  expiry, `st7789_cancel()` masks the SPI interrupt, clears `DMACR`, ABORTs
  and INITs both channels with bounded polls, resets the FIFOs, and detaches
  a job the SDK HWI may already have queued for its SWI. Counters and
  snapshots record each event (`LCD TIMEOUTS`, `LCD DMA STATUS`).
- **Why:** chip-limits #9. Before M1b, a lost completion hung the LVGL and
  console tasks.
- **Where:** `platform/cc35xx/st7789.c`, `st7789_dma_diag.c`;
  `docs/m1b-dma-timeout.md`.
- **Upgrade check:** the field names of `SPIWFF3DMA_Object` (`headPtr`,
  `completedTransfers`, `transferSize`) that the detach step touches.

## 5. Host DMA priority (`PRIOCFG`)

- **SDK:** no API. Boot value `0x1f0f0f00` (bit 0 `PRIOEN` = 0, round robin).
- **We do:** `LCD DMA PRIO lcd` writes `0x08010001` to
  `HOST_DMA_TGT_BASE + 0x18`: priority on, CH0 (LCD TX) first, CH1 (LCD RX)
  second, at most 8 blocks. `off` restores the value captured at the first
  `st7789_open`.
- **Why:** chip-limits #9. With priority off, the LCD RX request starves
  behind the HIF channel (11), RX overflows and the SDK cancels the job. With
  priority on: 0 cancels in 120 s of 1 MB/s UDP, against 4 and a latch.
- **Status:** a runtime command now. M1d is planned to make it the default at
  SPI open.
- **Where:** `platform/cc35xx/st7789.c` (`st7789_dma_priority`),
  `st7789_dma_diag.c` (`st7789_dma_priority_value`).
- **Upgrade check:** whether a new SDK or the wireless firmware writes
  `PRIOCFG` itself, and HIF throughput with the LCD channels ahead of it.

## 6. TX-only LCD DMA (proposed)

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

1. Keeps `SPI_open` for pins, power dependency, clock and HWI construction.
   After opening, it redirects the SDK's HWI to our handler with
   `HwiP_setFunc((HwiP_Handle)&object->hwi, ...)`, which the FreeRTOS DPL
   provides (`HwiPWFF3_freertos.c`). It switches the handler back before any
   SDK close or reopen.
2. Starts each pixel chunk on the TX channel only, using the SDK's
   `DMAWFF3_connectChannel`, `configureChannel` and `startTransaction`, with
   `DMACR = TXEN` and `IMASK = DMATX`. RXOVF stays masked.
3. On `DMATX`, starts the next chunk right away. The TX FIFO is still
   draining, so consecutive chunks overlap with no gap on the wire. On the
   last chunk, it signals the waiting task.
4. Before toggling DC or changing `DSS`, waits for `STA.BUSY = 0` (one FIFO
   depth, a few µs at 40 MHz), then resets the FIFOs, which also clears the
   stale RX.
5. Keeps the bounded cancel (#4), now for a single channel.

**What it would buy:**

- The chip-limits #9 failure mode is gone, not just made unlikely. LCD
  starvation only stretches the wire time.
- It frees the 16 KB DMEM RX buffer (#1) and DMA channel 1, and halves the
  LCD's host-DMA traffic. The RX writes also competed with LVGL for DMEM
  bandwidth.
- DMA priority (#5) no longer matters for correctness, so it can be set for
  Wi-Fi throughput: off, or HIF first.

**Cost and risk:**

- About 150 lines of our own DMA/HWI code for the pixel path.
- It depends on the `SPIWFF3DMA_Object.hwi` field and the inline `DMAWFF3`
  API, which must be rechecked on SDK upgrades.
- It must follow the same memory rules: no 16-bit DMA from DTCM, at most
  16,383 bytes per job.
- **Check on the panel:** with `HWCSN`, a starved TX FIFO raises CS between
  bytes. This can already happen today (the TX channel also starves), but it
  wasn't checked on screen. The ST7789 should keep writing RAMWR data across
  CS gaps.

**Status:** proposed 2026-11-20 as an alternative or follow-up to M1d. Not
built.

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
  26-46 ms (`XMEMWFF3.c:1321-1331`). The boot-only policy stays until M1d
  and the FR1 upload and A/V rows pass.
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

## 12. Encoder: register-level GPT1 QDEC

- **SDK:** the timer driver has no quadrature decoder mode.
- **We do:** set up GPT1 QDEC registers directly, adapted from doom
  (reference chip-limits #14). The TRM guarantees the 256-sample filter only
  in capture mode, so QDEC filtering is unverified.
- **Where:** `platform/cc35xx/encoder.c`, built with `CC35_ENCODER=1`.

## 13. Linker app-slot size

- **SDK/Toolbox:** the generated `ti_build_linker.cmd.toolbox` keeps
  `FLASH_SIZE = 0x2fb000` even when the vendor storage reservation moves the
  app slot.
- **We do:** constrain FLASH + FLASH_INT_VEC to `0x1bb000` in
  `cc35xx_freertos.cmd`. `tools/fw_audit.py` checks the result against the
  generated flash map.
- **Why:** chip-limits #4.

## 14. Build-time SysConfig additions

- **We do:** `configure-wifi.ps1` appends network_terminal's RTOS settings
  (time slicing, timer task priority 9, a 320 KiB heap) and
  `CryptoKeyKeyStore_PSA` to a copy of `spi_screen.syscfg` under `build/`.
  `stage-toolbox.ps1` runs a private copy of the Toolbox so the installation
  is never written to. The UART2 RX ring is raised from 256 B to 8 KiB.
- **Upgrade check:** the module and option names in the new SysConfig
  metadata.

## Open items (not yet worked around)

- When the SDK cancels a job, its FAILED callback arrives after our 20 ms
  deadline. The SWI latency wasn't measured (`docs/m1c-dma-abort.md`).
- With the stock HIF variant (`CC35_WIFI_BOUNCE_CPU=0`) the console can hang.
- lwIP `pbuf_used` statistics underflow under load.
- The SDK starts both SPI channels with `remainingBytesBurst=true`, which
  driverlib documents as HIF-only (`dma.h:244-258`). Its effect is unknown.

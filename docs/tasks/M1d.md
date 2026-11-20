# M1d: TX-only LCD DMA (no RX channel, no RX overflow)

**Starting point:** the latest commit (M1c results and the TX-only proposal are in). Read first:

- `AGENTS.md`
- `docs/software-limitations.md`: all of it, especially #1-#6. **#6 is the design for this task.**
- `docs/chip-limits.md` #1 and #9, `docs/m1c-dma-abort.md`, `docs/m1b-dma-timeout.md`
- `platform/cc35xx/st7789.{c,h}`, `st7789_dma_diag.{c,h}`, `st7789_diag.{c,h}`, `st7789_math.{c,h}`, `lcd_console.c`
- `firmware/cc35xx/makefile`, which shows how `CC35_DMA_TRACE` / `CC35_FLASH_RADIO_TEST` are wired as validated 0/1 variables
- SDK, read-only, under `C:/ti/simplelink_wifi_sdk_10_20_00_39/`:
  - `source/ti/drivers/spi/SPIWFF3DMA.{c,h}`. Look at: `transfer` (~692-830), `hwiFxn` (366-515), `configNextTransfer` (1020-1131), `primeTransfer` (1339-1363), `initDMA` (1646-1665), `close` (183-210).
  - `source/ti/drivers/dma/DMAWFF3.h`: the inline `connectChannel`, `startTransaction`, `clearInterrupt` and `getRemainingBytes`.
  - `source/ti/drivers/dpl/HwiP.h` (`HwiP_setFunc`) and `kernel/freertos/dpl/HwiPWFF3_freertos.c`
  - `source/ti/devices/cc35xx/inc/hw_spi.h` (IMASK/RIS/MIS/ICLR, DMACR, STA)
  - `source/ti/devices/cc35xx/driverlib/dma.{c,h}`
- TRM text, read-only: `C:/Users/ido42/Documents/Repos/doom_cc35/build/trm.txt`, SPI chapter 18.3 (FIFOs, 18.3.3 interrupts, 18.3.6 HWCSN).

## Why

The SDK SPI driver is always full duplex. It runs an RX DMA channel even though the LCD's MISO is not connected. When that RX request starves behind HIF, RX overflows and the driver cancels the job (chip-limits #9).

In controller mode, the hardware tolerates both conditions:
- A TX-only transfer with an overflowing RX FIFO is harmless (TRM 18.3.3).
- A starved TX FIFO just pauses the clock.

So for pixel jobs we stop using `SPI_transfer` and drive the TX channel ourselves. `LCD DMA PRIO` then stops being needed for correctness.

## Boundaries

- No git writes, no hardware, no COM ports, no flashing, no network. Never open any `secrets/` folder. SDK, `C:/ti`, doom_cc35 and `third_party/lvgl` are read-only.
- Only `st7789.c` (and new `st7789_*` helpers) may touch the LCD SPI/DMA registers. Keep everything else on the `st7789_*` API unchanged.
- Don't change the window/stream logic (F4), the memory policy (16-bit DMA only from DMEM; 8-bit wire-order may come from DTCM), or the chunk limit (16,382/16,383 bytes).

## Deliverables

### 1. Build switch `CC35_LCD_DMA_SDK` (default 0)

A makefile variable, validated 0/1 like `CC35_DMA_TRACE` and combinable with it and with `CC35_FLASH_RADIO_TEST`.

| Value | Path | Notes |
|---|---|---|
| 0 (default) | TX-only (below) | `st7789_rx` (16 KB DMEM) must **not** exist in this build |
| 1 | Today's `SPI_transfer` path, unchanged | Including `st7789_rx` and the SDK callback; kept for A/B on the board |

### 2. TX-only pixel path (default build)

**Setup:**
- Keep `SPI_open` / `SPI_close` exactly as now, for pins, power dependency, clock, DSS and HWI/SWI construction.
- After every successful `SPI_open`, redirect the SDK's SPI HWI with `HwiP_setFunc((HwiP_Handle)&object->hwi, st7789_tx_hwi, 0)`.
  - Assert at compile time, or document, the field name and type you rely on.
  - `SPI_close` destructs that HWI, so a reopen sets it again.
- No pixel job may call `SPI_transfer`, touch `object->headPtr` and friends, or rely on the SDK SWI.

**Each job:**
- Keep the existing validation in `st7789_start`.
- Connect the TX channel to the SPI TX event (`DMAWFF3_connectChannel(attrs->txDmaChannel, attrs->txChannelEvtMux)`). Doing it once per job, as the SDK does, is fine.
- Hold `PowerWFF3_DISALLOW_SLEEP` for the job's life, balanced on every exit including cancel.
- Clear stale SPI flags.
- Set `IMASK` to DMATX only. **RXOVF and DMARX stay masked.**
- Set `DMACR` to TXEN only. **RXEN is never set.**
- Call `DMAWFF3_startTransaction(tx, src, TXDATA, bytes, true)`. `true` matches the SDK; record the choice in software-limitations #6 and its open item.
- The SDK already configured the channel word size and FIFO destination at open (`initDMA`). Don't reconfigure them unless you show why.

**HWI (`st7789_tx_hwi`):**
- Read and clear MIS. On DMATX with 0 remaining bytes:
  - clear the channel interrupt and `DMACR.TXEN`;
  - release the constraint;
  - mark the job done and give `st7789_async.done` from ISR with `portYIELD_FROM_ISR`.
- Count everything else as unexpected (bits seen), and never deref SDK lists.
- No printf.

**Wire completion:**
- DMATX means the DMA has written the last byte into the FIFO, not that it has left the wire.
- The source buffer may be reused at DMATX.
- Before anything that changes the wire, wait with the existing bounded poll (`st7789_fifo_idle`-style, TFE && !BUSY): a DC edge, a DSS change, `SPI_close`/reopen (pixel-width switch, `LCD HZ`, init) or cancel.
- Measure and record the longest of these waits.
- Back-to-back pixel chunks of the same width must **not** wait for idle. Starting the next DMA while the FIFO still drains is the point.

**RX FIFO:**
- It fills and overflows on every job. That's expected.
- The polled command path already drains RX before DC edges; keep that.
- Clear RIS RXOVF where the command path clears flags today.

**Timeout and cancel:**
- Keep the M1b deadline and the race-free recheck in `st7789_wait`.
- Replace the SDK-specific detach in `st7789_cancel` with a TX-only cancel:
  - IMASK=0, clear DMACR;
  - ABORT then INIT the TX channel with bounded polls, preserving JCTL as now;
  - FIFO reset, clear flags, clear the channel interrupt and the NVIC pending bit;
  - release the constraint if held;
  - re-enable and reapply HWCSN, and verify idle.
- Keep the latch/rearm semantics (`st7789_recovery_*`).

**Priority:** `LCD DMA PRIO` stays a runtime command. The boot default stays the boot value (off) in both builds; the board A/B decides the final default.

### 3. Diagnostics

- `LCD DMA STATUS` prints `path=txonly|sdk` first.
- TX-only adds `jobs`, `completed`, `unexpected` (count plus OR of the bits seen), `idle_wait_max_us` and `cancels`, keeping the existing SDK counters (zero in the TX-only build) so `tools/` parsers keep working.
- `LCD TIMEOUTS` and the snapshots keep working in both builds. In the TX-only build the RX-channel fields may read whatever the hardware shows; label them, don't hide them.
- Put any pure decision logic (HWI step, counters, idle-wait accounting) in a portable helper with host tests in `tests/fw` (`test_st7789_timeout.c` / `test_dma_diag.c` style). Update `test_console.c` for the new STATUS line.

### 4. Docs

- **`docs/software-limitations.md`:**
  - #6 moves from proposed to "in use (M1d, board pending)", with what was built and the SDK object fields relied on.
  - #1 says the RX buffer exists only with `CC35_LCD_DMA_SDK=1`.
  - #4 describes the TX-only cancel.
  - The summary table follows.
- **`docs/firmware.md`:** an M1d section (design, build switch, commands).
- **`docs/memory-map.md`:** a before/after size table against the M1c default (signed 1,711,596, DTCM 51,881, DMEM 484,541). Use `scripts/memmap.ps1`.
- **`docs/ROADMAP.md`:** M1d becomes "built, board pending".
- Leave the board-result sections for the reviewer.

## Acceptance

- [ ] `scripts/build-fw.ps1` passes for default, `CC35_LCD_DMA_SDK=1`, and `CC35_LCD_DMA_SDK=0 CC35_DMA_TRACE=1`, with 0 warnings in our files. If the sandbox can't link (it couldn't read `build/assets-short.bin` in M1c), say so exactly and leave it to the reviewer. Don't work around it.
- [ ] `scripts/check.ps1` passes.
- [ ] Default build: no `st7789_rx` symbol in `build/fw/spi_screen.map`, and no `SPI_transfer` call on the pixel path. The `CC35_LCD_DMA_SDK=1` build is behaviourally the M1c code.
- [ ] The build dir is left with the **default** build.

## Board plan (reviewer, not you)

1. Default image: `LCD INIT`, `LCD TEST`, `LCD RAW` and `LCD BENCH` in all three `LV MODE`s. Wire rate must stay ≥ the F4 figure (98.9%). `LCD DMA STATUS` must show `path=txonly` with 0 unexpected.
2. Join Wi-Fi. Run 10 min of LVGL with 1 MB/s UDP, then pack uploads, with PRIO off: 0 timeouts, 0 cancels.
3. Repeat step 2 with PRIO lcd. Compare UDP `rx_failed` and the upload KB/s between off and lcd, and against the `CC35_LCD_DMA_SDK=1` image with PRIO lcd.
4. If clean: rerun FR1 rows 3-4 (uploads, A/V + flash stress).

## Final message format

1. Files changed (one line each).
2. Design choices and any deviation from this spec, with reasons. In particular: SDK object fields relied on, the burst flag, and where you wait for idle.
3. Build/check results with sizes (default vs `CC35_LCD_DMA_SDK=1`: signed, DTCM, DMEM), or the exact failure.
4. Exact board commands and the expected output for steps 1-3 above.
5. Risks and things you couldn't verify.

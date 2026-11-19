# M1b: LCD SPI DMA completion lost under Wi-Fi load (console hang)

**Starting point:** latest commit (FR1 checkpoint). Read first:

- `AGENTS.md`, `docs/tasks/F4.md`
- `platform/cc35xx/st7789.{c,h}`, `st7789_math.{c,h}`, `lcd_console.c`, `lvport.c`
- `platform/cc35xx/sys_stats.c` (the SPI begin/end/error hooks)
- `platform/cc35xx/wifi_hif.c`, `wifi_xmem.c`
- doom_cc35 `docs/chip-limits.md` #1 and #6 (read-only)
- SDK, read-only:
  - `C:/ti/simplelink_wifi_sdk_10_20_00_39/source/ti/drivers/spi/SPIWFF3DMA.c`
  - the host DMA driver it uses (`ti/drivers/dma/*`)
  - `.../wifi_platform/cc35xx/plat/hif.c` and `bus_hif.c` (channel 11)

## Symptom (board #2X, reproduced 2026-11-20)

**Trigger:** Wi-Fi joined, repeated 4.7 MB `POST /pack` uploads (`tools/radioload.py <ip> --upload build/av.bin --ping`) and, about 2 s after they start, a console command (`FLASH STRESS 2`, or the M1 perfrun scenario).

**Effect:**
- The console stops echoing and never answers again.
- `/status` and uploads time out (TCP connect fails); ping still answers.
- It does not recover after the uploads stop.
- It was first seen at the end of the M1 perfrun wifi-upload scenario (`spi_pct=99`, `spi_errors=1`).
- It does **not** happen on every upload: three back-to-back uploads with console traffic passed.

**Probe halt in the hung state** (CPU idle, `pxCurrentTCB`=IDLE):

```text
SPI1 IMASK=0x181  (RXOVF | DMARX | DMATX enabled)
SPI1 RIS  =0x070  (TX | TXEMPTY | IDLE; DMARX and DMATX NOT set)
SPI1 DMACR=0x101  (TX and RX DMA requests still enabled)
SPI1 STA  =0x00f  (TX FIFO empty, RX FIFO empty, not busy)
```

So the SPI sent every byte the DMA gave it and is idle. But the DMA never signalled done for either direction, so the SDK completion HWI never ran. The DMA enables are still set, because the HWI clears them before the callback. `st7789_wait` then blocks forever. That task, or a task waiting on it, is the console path.

**Hypothesis:** a host DMA channel job stops before its count completes while the Wi-Fi HIF moves traffic. Possible causes:
- channel arbitration;
- HIF touching shared DMA state;
- something in our F4 polled-command path leaving the channel or SPI in a state where the next job never completes.

This is unproven. The task is to make it **observable and recoverable**, and to find the cause if the data shows it.

## Deliverables

### 1. Bounded `st7789_wait`

- Every wait on DMA completion gets a timeout, derived from the job size at the configured SPI rate plus a margin. For example, `max(20 ms, 4 × wire time)`. No unbounded semaphore waits remain in `st7789.c`.

**On timeout**, in this order:

1. **Snapshot**, before touching anything:
   - SPI1 IMASK/RIS/MIS/DMACR/STA/CTL0/CTL1;
   - for both LCD DMA channels: the host DMA channel registers (enable, request, remaining count/control word, source/destination pointers, status), using the channel numbers the SDK SPI object actually holds;
   - any global DMA status/error registers;
   - the job: mode, bytes, window, elapsed µs;
   - the Wi-Fi HIF stats at that moment.
   Document every register's address and meaning from the TRM/driverlib headers.
2. **Recover:**
   - cancel through the SDK (`SPI_transferCancel` or equivalent);
   - make sure the DMA request enables are clear;
   - re-enable the SPI the same way F4 does;
   - invalidate the window stream (new reason `TIMEOUT`);
   - count it.
3. **Recovery outcome:**
   - if recovery succeeds, the frame continues or is dropped cleanly, and LVGL keeps running;
   - if a second timeout follows immediately, mark the display not ready (existing `st7789_error` path) rather than loop.
4. **Console output:** no printf in the timeout path. `LCD STATS` and a new `LCD TIMEOUTS` print the counters and the last snapshot.

### 2. Make the console path independent of a stuck LCD

If the console task itself can block on LCD/LVGL work, bound that wait too. Then `LCD TIMEOUTS`, `SYS CPU` and `WIFI STATUS` still answer after a failure. Say which task(s) were blocked, and on what.

### 3. Root-cause evidence

- Read the SDK SPI DMA and host DMA driver code, plus HIF/`bus_hif.c`, for anything that can stop or reconfigure another channel's job. Examples: a global DMA disable or reset, a shared channel-select or request register, priority settings, a "clear all" on error.
- Report findings with file:line.
- If the F4 polled-command path can leave the SPI with DMACR bits, RX data or interrupt flags that make the next DMA job lose its completion, fix it and explain.

### 4. Tests and docs

- Host tests for the timeout computation, the recovery state machine (recover, then a second-timeout latch) and the snapshot/format, with fakes.
- `docs/firmware.md`: the new counters and commands. `docs/chip-limits.md`: an entry only if the cause turns out to be silicon/SDK.

## Boundaries

No git writes, no hardware/COM/network/probe, never open `secrets/`. `third_party/lvgl`, doom_cc35 and `C:/ti` are read-only. AGENTS.md rule 9.

## Acceptance

- [ ] `scripts/check.ps1` passes.
- [ ] `scripts/build-fw.ps1` (default) and `-MakeVariables 'CC35_FLASH_RADIO_TEST=1'` build with 0 warnings in our files, and audits pass. Report the size/RAM deltas.
- [ ] No unbounded wait remains on the LCD DMA path. LCD benchmarks are not slowed: the timeout path costs nothing on success. State the per-frame overhead.

## Final message format

1. Files changed.
2. Root-cause findings (SDK file:line), or what is still unknown and what the snapshot will tell us.
3. Timeout/recovery design, and which task was blocking the console.
4. Exact reviewer board steps: the repro command above, expected `LCD TIMEOUTS` output, how to tell recovery worked.
5. Risks.

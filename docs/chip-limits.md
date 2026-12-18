# CC35xx chip limits

The established limits and measurements remain in the read-only
[doom_cc35 log](../../../doom_cc35/docs/chip-limits.md), especially #1, #3,
#5, #6, #9, #10 and #13. This file records findings specific to this project.
Do not treat an offline build as a hardware measurement.

## 1. 8-bit SPI DMA from DTCM works (16-bit does not)

- **When / task:** 2026-11-17, F1.
- **Scenario:** render RGB565 bands into the 160 MHz DTCM and DMA them straight
  to SPI1 without staging in the 80 MHz DMEM.
- **Limit:** 16-bit SPI DMA from DTCM zeroes alternate words (reference #3).
  **8-bit SPI DMA straight from DTCM is correct**: the owner verified the
  data is intact on an earlier test, and on board #2X (2026-11-17, F1 image)
  `LCD SRC dtcm8` and `LCD BENCH` ran without transfer errors at 40 MHz.
- **Cost:** none for the wire path. `LCD BENCH 100` on board #2X, full
  240x240 frames, 34-row double-buffered bands, 40 MHz:

  | Path | frame_us | MB/s | band fill us/frame | swap us/frame | 8/16-bit switch us |
  |---|---:|---:|---:|---:|---:|
  | dmem16 | 25,989 | 4.43 | 19,149 | 0 | 45 |
  | dtcm8 | 25,712 | 4.48 | 17,506 | 0 | 0 |
  | dtcm8c | 25,889 | 4.45 | 17,506 | 1,282 | 0 |

  The frame time is wire-bound (theory 23,040 us); band filling overlaps the
  DMA. The bench's fill is arithmetic-heavy, so its 9% DTCM advantage
  understates the memory-speed difference; F2's LVGL numbers are the real
  comparison. The CPU swap costs ~3.6 cycles/pixel, so LVGL's native
  `RGB565_SWAPPED` rendering (`dtcm8s`) is preferred over `dtcm8c`.
- **What we did:** direct DTCM DMA only for wire-order 8-bit transfers;
  native DTCM requests CPU-stage/swapped into DMEM. Dedicated linker regions
  and build audit prevent accidental 16-bit DTCM DMA or misplaced DMEM buffers.
- **Evidence:** reference #3 reports owner-confirmed 8/32-bit success;
  `platform/cc35xx/st7789.c`, portable policy tests, `build/fw/spi_screen.map`
  and `build/fw/memory.json`; board #2X console log above. Panel not attached
  during the run, so the bytes were not checked on screen here.
- **Wish:** documented, working DMA widths for every internal memory region.

## 2. Retained PSRAM pack: doom #13 confirmed in code, not yet on this board

- **When / task:** 2026-11-18, P1 (implemented offline; board confirmation pending).
- **Scenario:** keep the uploaded asset pack in PSRAM across `RESET` so it does
  not have to be uploaded again.
- **Limit:** reference #13 applies unchanged: the boot chain rewrites the first
  4 KiB of PSRAM and low DRAM on every reset, and `Power_reset()` (RSTCTL.SOCAON)
  is invisible to `PowerWFF3_getResetReason()`. PSRAM is write-back cached with
  only a full-cache flush (`DCacheFlush()`, no range operation, SDK `dcache.h`),
  so dirty pack/header lines are lost at reset unless flushed first.
- **Cost:** 64 bytes of PSRAM (retained header), one cache flush before and after
  each header write, and a full CRC validation of the retained bytes on every
  boot that finds a committed header (the header alone is not trusted).
- **What we did:** `.asset_psram_hdr` (0x60001000, 64 B) and `.asset_psram`
  (0x60001040) are NOINIT in `cc35xx_freertos.cmd`; `tools/fw_audit.py` rejects
  a build where either appears in a boot zero-init/copy record or is not
  UNINITIALIZED/NOLOAD. Pack data is flushed before the header that vouches for
  it; every uploader invalidates the header before the first pack byte.
- **Evidence:** the code and map (`build/fw/spi_screen.map`, copy-table
  records exclude the retained range), host tests `asset_retain`. The
  doom measurement (`WADFLASH WARM ok`, only page 0 differing) is the only
  hardware evidence so far; this project's board test is in `docs/tasks/P1.md`.
- **Wish:** same as #13: a documented list of RAM/PSRAM ranges the boot ROM/BL2
  touch on watchdog and fault resets, not only on `Power_reset()`.

## 3. The SDK's whole-D-cache flush must run with interrupts masked

- **When / task:** 2026-11-18, P1 board test (board #2X, Wi-Fi image).
- **Scenario:** flush the D-cache so the retained PSRAM pack header reaches the PSRAM array (PSRAM is write-back cached; `driverlib/dcache.h` only offers whole-cache flush/invalidate).
- **Limit:** calling `DCacheFlush()` with interrupts enabled while Wi-Fi is active hung the board solid (console and HTTP dead): once at the start of a `POST /pack` upload, once in `RESET` right before `Power_reset()`. The SDK's own XMEM users and doom_cc35 always call it under `HwiP_disable()`/`HwiP_restore()` (doom `docs/udma.md`); the TRM/driverlib don't state the requirement.
- **Cost:** two board hangs and reflashes during review.
- **What we did:** one wrapper, `cc35_cache_flush()` in `platform/cc35xx/bringup.c`, masks interrupts around `DCacheFlush()`; every caller (retain begin/commit/forget, `RESET`) uses it. No raw `DCacheFlush()` calls remain.
- **Evidence:** board #2X 2026-11-18: hang reproduced on upload and on `RESET`; with the wrapper, uploads (730–740 KB/s) and `RESET` → `ASSET RESTORED ... ms=600` work.
- **Wish:** documented interrupt/ordering rules for the D-cache maintenance functions.

## 4. Toolbox 4.3.23 linker FLASH_SIZE ignores vendor-specific storage

- **When / task:** 2026-11-18, P2 offline builds; also documented in doom's
  `docs/hardware.md` flash-layout section (not its chip-limits #8).
- **Scenario:** reserve 1,280 KiB with `memory.vendor_specific_max_size_kb`
  for a persistent opaque pack, keeping TI BL2/WSOC/NVS/keys and OTA disabled.
- **Limit:** generated `ti_flash_map_config.c` correctly moves the app to
  physical `0x245000` with size `0x1bb000`, but generated
  `ti_build_linker.cmd.toolbox` still defines `build_linker_toolbox_FLASH_SIZE`
  as `0x2fb000`. Using that stale define would let the linker accept an image
  larger than the actual app slot.
- **Cost:** a fixed board-layout constant in the application linker command
  file; no runtime cost. Reserving the store reduces signed payload capacity
  to 1,806,336 B, and both builds use a short built-in fallback pack.
- **What we did:** explicitly constrain FLASH + FLASH_INT_VEC to `0x1bb000`;
  audit that span against the generated physical slot and signed payload
  budget, require >=64 KiB signed headroom, and check exact vendor/NVS/key/app
  addresses in the audit and boot-time storage adapter before opening XMEM.
- **Evidence:** `build/fw/syscfg/ti_flash_map_config.c`,
  `build/fw/syscfg/ti_build_linker.cmd.toolbox`, linker map, `memory.json`,
  `firmware/cc35xx/cc35xx_freertos.cmd`, `tools/fw_audit.py`.
- **Wish:** derive the linker FLASH_SIZE from the same app-slot calculation
  as the generated physical flash map.

## 5. I2SWFF3 close can spin forever after an aborted drain

- **When / task:** 2026-11-18, A5b; A5 board #2X console hang after Wi-Fi join.
- **Scenario:** a >100 ms I2S stall triggers the 50 ms recovery drain; it
  times out, stops clocks and writes NEXT=0. The next play closes the handle.
- **Limit:** SDK 10.20.00.39 `I2SWFF3.c:167-169` spins on input/output current
  and next pointers without a timeout. `I2S_stopClocks` writes AIFDMACFG=0
  and disables clocks; it does not clear read-only AIFOUTPTR (0x2c).
  `I2SSetOutPointer` only writes AIFOPTNXT (0x28). Stopping clocks before
  current reaches zero violates the graceful stop precondition in driverlib
  `i2s.h:397-420`; it is a DMA abort, not a safe SDK close. PRCM/driverlib
  expose no documented I2S peripheral-reset API.
- **Cost:** original console task can spin indefinitely while HTTP/ping work.
  Retaining the handle reserves its pins/dependency while idle. A rate change
  with stuck pointers is rejected until a same-rate playback drains cleanly.
- **What we did:** retain the handle for same-rate starts; close only at a
  rate change after all four pointers read zero with DMA/interrupts stopped.
  Bound start/stop acknowledgements at 250 ms, cancel requests/DMA/source
  ownership on timeout, report errors and cumulative timeout counters.
  A5c supersedes the same-rate retry advice after a terminal failure; see #7.
- **Evidence:** `platform/cc35xx/audio_i2s.c`, corrected fake in
  `tests/test_audio_i2s.c`, SDK driver and register definitions above;
  `docs/audio.md` has the original board report and pending regression steps.
  No board register capture or new hardware validation is claimed.
- **Wish:** a timeout-capable SDK stop/close and documented peripheral abort/reset.

## 6. Wi-Fi join can starve the priority-2 audio refill task

- **When / task:** 2026-11-18, A5b analysis of the A5 board report.
- **Scenario:** a 20 s tone streams while Wi-Fi joins; 29 watchdog underruns
  and recoveries were reported (>100 ms without confirmed completion).
- **Limit:** SDK transport/TCPIP run at priority 7, CME/supplicant and events
  at 8. `cme_connection_mng.c:6616-6648` computes PMK synchronously with
  4096 PBKDF2-SHA1 iterations; its comment at 335-338 explicitly warns about
  seconds of lower-priority starvation. HIF also busy-waits and OSI critical
  sections mask interrupts/disable scheduling. These mechanisms can outlast
  the audio ring (23.22/46.44 ms); exact contributions to the observed gaps
  need board tracing. This is distinct from doom limit #7's secure-XMEM DMA
  problem, whose CPU bounce workaround is already in this application.
- **Cost:** join-time audio glitches/replay and recovery retries; increasing
  the watchdog alone cannot prevent ring starvation.
- **What we did:** retain priorities and the 100 ms watchdog; use bounded
  recovery/lifecycle with clean error returns. Recommend joining before A/V.
  Raising audio above CME also preempts HIF and cannot bypass masked IRQs;
  that scheduling change is not justified without latency measurements.
- **Evidence:** SDK task constants/calls and PMK path listed in
  `docs/audio.md`, original A5 board report; no new latency measurement.
- **Wish:** yielding/accelerated key derivation and bounded SDK critical sections.

## 7. I2S can remain wedged after Wi-Fi join; no documented peripheral reset

- **When / task:** 2026-11-18, A5c; reviewer probe of A5b on board #2X.
- **Scenario:** a running 20 s tone dies at about 48,000 samples across join;
  38 recoveries all hit busy drains. A later 44.1 kHz close/reopen also fails
  to produce a completion. HTTP/ping and scheduler remain alive.
- **Limit:** `I2SWFF3` reinitialization is not a documented peripheral reset.
  AIFOUTPTR (+0x2c) is read-only; setting OUT-NEXT (+0x28) to zero does not
  clear it. Power dependency cycling (`PowerWFF3.c:474-536`) only gates
  CLKCFG=0/1, also performed by the unsuccessful close/reopen. Driverlib PRCM,
  I2S, Power and device register headers expose no documented I2S reset;
  WCLK counter reset is not a peripheral reset. No verified supported
  peripheral revival is known; this does not prove all silicon recovery
  sequences impossible. Exact first-fault registers were not captured.
- **Cost:** audio requires whole-device RESET after persistent no-progress
  recovery. Join-time PBKDF2/HIF starvation is the strongest supported trigger
  mechanism; PLL changes inside opaque radio firmware remain unexcluded.
  Starts after join work in the A5 reviewer results.
- **What we did:** cap at three consecutive failed recovery attempts, clear
  the streak only on confirmed sample advancement, drain/abort and latch
  `failed=1`. Refuse subsequent starts (and unsafe busy rate changes) with
  a clear RESET-required error. Bound A/V using confirmed completions, a
  5 s stall and duration + 3 s overall. Add pointer/clock/DMA/IRQ/WCLK and
  constraint ownership/count diagnostics; no reserved-register reset writes.
- **Evidence:** reviewer sequence/probe in `docs/tasks/A5c.md`; SDK
  `inc/hw_i2s.h:449-489,1299-1351`, `I2SWFF3.c:231-267,1070-1116`,
  `PowerWFF3.c:474-536`; real-service fakes in `tests/test_audio_i2s.c` and
  production-watchdog tests in `tests/test_av_watch.c`. See `docs/audio.md`
  for ranked hypotheses and exact reviewer commands.
- **Board confirmation (A5c image, 2026-11-18):** the failed state after the
  join reads `completed=46080 failed_recoveries=3 failed=1 out_current=0
  out_next=0 clkcfg=0x21 dma_config=0 irq=0 wclk=0 sleep_constraints=1
  dependency=1`. The OUT pointers are **zero**, so a stuck read-only OUTPTR is
  not what blocks the restart; clock gating and dependency look the same as a
  healthy idle state. `ASSET PLAY av_sync` then returns at once with
  `AUDIO ERROR ... failed=1` instead of hanging. After `RESET`, with Wi-Fi
  joined **before** audio starts, the tone and all four A/V clips play at the
  A5 numbers. Workaround for the product: never have I2S running during a
  Wi-Fi join (start audio after the join, or stop it before joining).
- **Wish:** documented I2S abort/reset and a Wi-Fi join path that cannot
  starve audio beyond its ring depth.

## 8. Flash writes work with the radio up; each sector erase masks interrupts for 26-46 ms

- **When / task:** 2026-11-20, FR1 board matrix (board #2X).
- **Scenario:** decide whether doom #7 ("no flash writes while the radio runs") still holds, so that saves no longer need a reset.
- **Limit:**
  - No coexistence failure was found: about 4,800 sector erase/program/verify cycles plus 6,720 reads with the radio joined and under 1 MB/s receive load gave 0 data errors, 0 driver errors, no disconnects and 0 HIF errors, on both HIF paths.
  - The limit is latency. `XMEMWFF3_erase` holds `HwiP_disable()` for each whole sector erase (`XMEMWFF3.c:1321-1331`): 26-31 ms on average, at most 46 ms measured with LVGL paused.
  - With the stock SDK HIF (secure uDMA), flash calls also wait behind Wi-Fi jobs for up to 280 ms.
- **Cost:**
  - Every erase freezes LVGL for up to about 65 ms.
  - Audio (46 ms software ring) survived a full pass with LVGL paused (FR1), but with LVGL running an erase reached 47.6 ms and an A/V clip started during stress underran at frame 1 and latched audio off (M1d rerun, `docs/flash-radio.md`). Production pauses playback during slot erase. FE1 investigates an opt-in RAM interrupt path.
- **What we did:**
  - Measured it with the opt-in `FLASH STRESS` build (`docs/flash-radio.md`).
  - Kept the CPU-bounce HIF.
  - Production stays boot-only until M1c fixes the LCD DMA loss and an A/V + upload + stress run passes.
- **Evidence:** `docs/flash-radio.md` board results; DONE lines in the 2026-11-20 review logs.
- **Wish:** an erase-suspend or interrupt-friendly erase in `XMEMWFF3`, and a documented answer on whether the wireless core reads external flash at runtime.

## 9. LCD SPI RX DMA starves behind HIF; the SDK cancels the LCD job on RX overflow

- **When / task:** 2026-11-20, M1b and M1c (first seen in M1 perfrun 2026-11-19).
- **Scenario:** LVGL streams bands over SPI1 DMA (TX, plus the SDK's RX channel into a DMEM buffer) while Wi-Fi receives about 0.7-1 MB/s (pack upload or UDP).
- **Limit:**
  - The host DMA arbitrates channels 0/1 (LCD) and 11 (HIF) with priority disabled (`PRIOCFG=0x1f0f0f00`, bit 0 = 0).
  - While the Wi-Fi `transport` task runs `wifi_hif_read`, the LCD RX request can go unserved for longer than the SPI RX FIFO covers (about 1.6 us at 40 MHz, 8-bit). TX keeps clocking what is already in its FIFO, so RX overflows.
  - `SPIWFF3DMA_hwiFxn` treats RXOVF as fatal: it marks the job FAILED and runs `SPIWFF3DMA_transferCancel` (`SPIWFF3DMA.c:378-388`), which ABORTs both channels.
  - The FAILED callback arrives after the 20 ms M1b deadline (why the SWI is that late is not decomposed).
- **Evidence (M1c, `docs/m1c-dma-abort.md`):**
  - A probe DWT watch that halts only on ABORT writes caught `IRQ 5 -> HwiP_dispatch -> SPIWFF3DMA_hwiFxn -> SPIWFF3DMA_transferCancel -> DMAWFF3_disableChannel`, interrupting `transport` in `wifi_hif_read`.
  - `LCD DMA STATUS failed` equals `LCD TIMEOUTS count` (7/7 and 4/4).
  - A reviewer note on 2026-11-20 said the snapshot ruled this out (DMACR/IMASK still set). That was wrong: the snapshot follows the cancel's final `initHw`.
- **Cost:**
  - Before M1b: a permanent hang of the LVGL and console tasks.
  - After M1b: bounded recovery. 4-5 cancels per minute at 1 MB/s; two in a row latch the display off.
- **What we did:**
  - `LCD DMA PRIO lcd` (`PRIOCFG=0x08010001`: CH0 first, CH1 second, at most 8 blocks) removed it: in 120 s of 1 MB/s UDP with LVGL running, 0 cancels and 0 timeouts over about 7,100 jobs, against 4 cancels and a latch with priority off.
  - Wi-Fi stayed healthy: `rx_failed=0`, and 27 pack uploads at 689 KB/s.
  - M1d (2026-11-20) removed the failure mode: TX-only LCD DMA, no RX channel. 10 min of LVGL + 1 MB/s UDP gave 0 timeouts and 0 cancels with priority off and on. Priority is now on by default because, with it off, the RTOS heap low-water mark dropped to 47 KB under UDP (134 KB with it on); see [software-limitations.md](software-limitations.md) #5-#6.
  - The SDK A/B path remains opt-in with `CC35_LCD_DMA_SDK=1` ([software-limitations.md](software-limitations.md) #6).
- **Side notes:**
  - The SDK starts both SPI channels with `remainingBytesBurst=true`, which driverlib documents as HIF-only (`dma.h:244-258`).
  - Firmware monitor-mode watchpoints are not available on CC35xx: `DAUTHSTATUS=0xaa` without the debug token; `DEMCR.SDME=1` with it.
- **Wish:** an SPI DMA mode that doesn't need an RX drain for write-only peripherals, and documented DMA priority guidance for HIF coexistence.

## 10. SPI FIFO reset is only safe while the SPI is idle (X1, board pending)

- **When / scenario:** 2026-11-22, bringing up a separate SPI0 NOR while the
  LCD uses SPI1.
- **Limit (TRM 18.3.2.4):** a FIFO flush (`CTL0.FIFORST`) "must be triggered
  when no SPI transactions are in progress". A flush during a transaction
  needs a second flush before the next transfer, and the in-flight data is lost.
- **Cost:** any code that flushes SPI0 while a flash read is moving bytes
  corrupts or drops that read. The SDK does exactly that from the SPI1 (LCD)
  open path (SDK bug, not silicon: `software-limitations.md` #15).
- **What we did:** one shared guard, held while bytes move, so no SPI0 flush
  can overlap a flash transaction. Details and upgrade check are in
  [software-limitations.md #15](software-limitations.md#15-spi0-reset-guard-for-the-second-spi-bus-x1).
- **Evidence:** TRM 18.3.2.4 (text extract), no board measurement yet.

## 11. HSM AES modes and DMA visibility (SIV1, board pending)

- **Scenario:** decrypt and authenticate an AES-SIV vendor update on board #2X.
- **Limit:** CC35xx exposes AES-CMAC and AES-CTR through the HSM. AES-SIV
  requires composition in the application. The HSM cannot directly DMA
  from PSRAM or external flash. The SDK requires whole-block segmented
  CMAC and CTR updates and nonzero input to segmented CMAC finalize.
- **Cost:** one CPU copy for each PSRAM chunk and internal I/O workspace for
  the HSM driver. SIV retains up to 31 plaintext bytes for the final CMAC.
- **Implementation:** portable S2V plus segmented CMAC/CTR, word-aligned
  DMEM staging, and zero-byte SysConfig bounce buffers. Empty CMAC uses
  one-step sign. CTR caches a partial keystream block across short updates.
- **Evidence:** SDK `HSMWFF3.syscfg.js:211`, `AESCMACXXF3.c:2247,2292`,
  `AESCTRXXF3.c:1524`, and the SIV map audit.
- **O1a Wi-Fi verifier:** the product keeps its HTTP task stack in the
  shared PSRAM heap. The SIV HSM adapter bounces DMA inputs from that stack
  into DMEM and uses aligned DMEM for HSM output. The opt-in linker places
  the SDK HSM mailbox and generated AES instances there as well. See the
  [O1a memory comparison](memory-map.md#o1a-wi-fi-verification).
- **I2S and the HSM (open question, not a known CC35xx limit):** comments in
  CC35xx-built SDK code (`AESCMACXXF3.c:1878`, `SHA2XXF3HSM.c:576,1675`,
  `SHA3XXF3HSM.c:577,1693`) cite errata SYS_211 and say I2S must not be used
  at the same time as the HSM. Tracked as software-limitations #17. SYS_211 is a **CC274xx** advisory (SWRZ161C: CAN
  and APU traffic together with DMA, I2S or HSM as bus initiators). The
  CC35xxE errata (SWRZ167, December 2025, the initial release) lists only
  RADIO_01, RADIO_02 and ADC_01. The HSM drivers are shared with the CC27xx
  family and on CC35xx only the HSM drivers take that lock, so the comment
  may be inherited. The two blocks do share one interconnect initiator
  ID group on CC35xx ("I2S/HSM", TRM SWRU626 `ERRSTA2`), so bus contention
  isn't excluded. Not a rule until the board test in software-limitations #17.

## 12. GPT1 period capture never fired on the fan tach (D9, cause not found)

- **When / task:** 2026-11-27, D9 fan bring-up (board #2X).
- **Scenario:** measure the Delta fan's tach on GPIO10 (BP.5) with GPT1 channel 0 in hardware period capture, so no CPU work is needed per pulse.
- **Limit:**
  - The pad carried a clean tach square wave: low 53% of the time, and the polled falling-edge count tracked duty (46, 104 and 162 edges/s at 30, 60 and 100%).
  - GPT1 counted (CNTR moving, `RIS` = TGT and ZERO), but `RIS.C0CC` never set, and `C0CC`/`PC0CC` stayed 0.
  - Setup used `C0CFG = PER_PULSE_WIDTH_MEAS | INPUT_IO | EDGE_FALL | OUT0_EN` (0x168), written while `CTL.MODE = DIS`, then `UP_PER`, with a 1 MHz tick (`PRECFG` 0x4f00) and the pad at IOSEL 9 (`gpt1_0`, `hw_iomux.h`).
  - doom_cc35 read the same pad through GPT1 channel 0 at IOSEL 9 in QDEC mode (doom chip-limit #14), so the routing probably works. The fault is more likely in the capture setup than in the pad mux. The TRM's mux table also gives IOSEL 10 for GPIO10 `gpt1_0` (same entry). Neither was isolated.
- **Cost:** one GPIO interrupt per tach edge, about 160/s at 4,900 RPM (well under 0.1% CPU). No pulse-width reading.
- **What we did:**
  - `platform/cc35xx/fan.c` muxes GPIO10 as a GPIO with a falling-edge interrupt and stamps each edge with `TimestampP` (125 kHz) into a 17-entry ring.
  - RPM comes from the median interval and `round(span / median)`, which rejects glitch edges without state. An adaptive gate tried first locked at 1/3 speed on spin-up (`docs/hardware.md` fan section).
  - The ISR and polled-edge RPM agree within 0.6%.
  - This also removes the RPM's dependence on the unverified GPT clock.
- **Evidence:** `FAN DIAG` before the change: `pad=1 low=254825/478465 ris=0x3 c0cfg=0x168 c0cc=0 pc0cc=0 tgt=250000 precfg=0x4f00`. `FAN CHECK` after: ratios 0.999, 0.996 and 0.998.
- **Next check (optional):** try `C0CFG` without `OUT0_EN`, with `EDGE_RISE`, and with IOSEL 10, or the SDK `GPTimerWFF3` capture API on the same pad.

## 13. SPI TX DMA request lacks a documented four-slot guarantee (VP1)

- **Scenario.** Feed four bytes per host DMA beat from DTCM to SPI1
  `TXFHDR32` while the controller shifts 8-bit frames.
- **Limit and evidence.** SWRU626 §18.3.2.1 describes the host TX request
  as FIFO not full. The limit can be one free byte. §18.6.14 ties
  `IFLS.TXSEL` to TX interrupt status. §18.3 and §18.6.18–22 describe
  atomic peripheral header updates and CS gating, with controller-mode
  byte order and repeated header writes unspecified. Neither an exact
  occupancy counter nor a TX-overflow flag appears in `STA` or `RIS`
  (§18.6.25 and §18.6.3).
- **Cost and workaround.** `LCD HDR32` drains the FIFO between test words
  and forces one host DMA beat from an empty FIFO. It reports FIFO
  status, sampled header flags and the count of received frames. The
  sample can establish byte order and transfer count. A stream needs
  a separate four-free-slot guarantee at every beat under load, so
  `hdr32` builds use host8 for playback pending board evidence.

## 14. Whole-slot erase stops the video for 17 s (O1c)

- **Scenario.** Install a product update over Wi-Fi into the inactive vendor slot of the 16 MB W25Q12PW
  OTA map (two slots of 6,754,304 B, `docs/siv-ota.md#16-mb-product-install-o1c`).
- **Limit.** `psa_fwu_start` and `psa_fwu_clean` erase the whole inactive slot sector by sector before the
  first data byte can be written (SDK 10.20.00.39, [software-limitations #24](software-limitations.md#24-lite-wi-fi-fwu-and-toolbox-working-directory)).
  Each 4 KiB sector erase masks interrupts for about 26 to 47 ms and the SDK waits up to 200 ms per sector for the
  flash to finish. The measured rate on the IS25WJ032F was 9.77 s for the 1,556,480 B lite slot
  (`docs/board-day1-results.md` day 2), 6.3 s per MB.
- **Cost.** The erase scales with the slot, not with the image: 1,649 sectors take about 42 s at that rate, before
  the data phase (the 1.76 MB demo image then needs 7 to 14 s at 250 to 125 KB/s). The W25Q12PW measured 17 s for
  the whole slot (about 10.3 ms per sector, see Evidence). During the erase the audio is
  paused (O1b2), the video stalls on the frozen audio clock, and every sector stalls the LCD for one masked
  interval. The HTTP request sits idle, so the PC's TCP send blocks (120 s timeout in `tools/siv_push.py`).
- **What we did.** Kept the 4 KiB flow of the lite image. Documented the wait in the demo script (start the video
  after `writing` appears). The two vendor slots can't shrink without leaving flash unused: Mem_cfg takes the
  size from the free space, capped at 8 MB (`tools/mb16_layout.py`).
- **Evidence.** Board #2X, 2026-12-04, W25Q12PW: the whole-slot erase (`ms_start`) took 17.0–17.1 s in 5 runs
  (about 10.3 ms per sector), well under the 42–75 s extrapolated above. An install started while `v_real` played
  held the picture and audio for 17 s, then wrote at 30 fps with no late frames or underruns. With the slot
  erased beforehand, the same install showed no still picture
  ([benchmark-experiments](benchmark-experiments.md#install-while-a-video-plays-erase-in-the-video-vs-pre-erased-slot-board-2x-2026-12-04)).
- **Wish.** An erase that only covers the manifest-declared image length, or a background pre-erase of the
  inactive slot (benchmark-spec E6) outside a demo.

## 15. I2S DMA can preload only two 256-frame blocks

- **Scenario.** Keep stereo PCM16 playing while XMEM masks the stock I2S
  interrupt across a 4 KiB sector erase.
- **Limit.** Two hardware pointers and the 8-bit end-frame index cap
  uninterrupted playback at 23.22 ms at 22.05 kHz or 11.61 ms at 44.1 kHz.
  The SDK splits larger software transactions and still must re-arm DMA.
- **Cost.** The 47.6 ms prior board maximum exceeds that bound at both
  rates. FE1's 60 ms reserve consumes 14,336 B of DMEM for PCM.
- **What we did.** Add an opt-in CRAM interrupt that re-arms existing DMEM
  PCM during an erase, with refill after XIP becomes available.
- **Evidence.** SDK `I2SWFF3.c:310–319,581–585,687–713`, `hw_i2s.h:190–204,458–465`,
  SWRU626 §22.5.5.2, and [FE1 findings and board procedure](erase-audio.md).

## 16. XIP instruction fetches can fault during the SDK's STIG erase window

- **Scenario.** An interrupt attempts to fetch a handler from external flash
  during `FlashSectorErase`.
- **Limit.** XIP instruction fetches depend on the cache, OTFDE and xSPI
  path (SWRU626 §8.6.1). The direct-access enable field in §8.9.1 Table 8-36
  documents an AHB error response when both access controllers are off.
  The 4 MB SDK STIG config keeps the direct-access bit set
  (`XMEMWFF3.c:1355–1372`). The STIG command status in §8.9.32 describes
  controller command progress. The SDK separately polls flash WIP across
  the erase (`FlashWFF3.c:222–259,806–848`). Direct-access enable alone
  provides no guarantee of a successful XIP read or a bounded stall during
  that interval.
- **Cost and workaround.** Treat XIP as unavailable throughout the sector
  call. Mode 2 runs only the audited CRAM I2S handler with DMEM PCM and
  defers the SDK's priority-0 RTC wake IRQ until the erase returns.
- **Evidence.** `FlashWFF3.c:1036–1055,1153–1175` disables OTFDE, switches
  the OSPI target, restores the path and forces a data read before return.
  The SDK explicitly warns that even the first fetch after switch-back can
  fault until the hardware settles. `driverlib/xip.c:174–183` requires
  execution outside flash while disabling OTFDE. The exact outcome of a
  fetch at any given cycle during an erase remains unmeasured on the board.

## 17. The SDK's whole-system task snapshot scans stacks

- **Scenario.** Sample per-task CPU at 4 Hz during audio and video playback.
- **Limit.** The SDK's FreeRTOS `uxTaskGetSystemState` scans the tasks'
  stack fill patterns with scheduling suspended. The API has no switch to
  skip that work.
- **Cost.** Suspension time depends on how much stack remains untouched.
  The board benchmark compares this path with the per-handle snapshot.
- **Workaround.** Keep a live task registry using the kernel hooks and call
  `vTaskGetInfo` with stack scanning disabled. Retain the whole-system
  snapshot for a registry count mismatch and for the benchmark control.
- **Evidence.** In SDK 10.20.00.39, FreeRTOS `tasks.c:3799` checks the
  per-handle scan flag and `tasks.c:3841` passes `pdTRUE` on the whole-system
  path. [SDK hook and upgrade checks](software-limitations.md#28-freertos-task-registry-and-posix-cleanup-gui4b)

## 18. No documented host DMA request route for GPT1

- **Scenario.** Stream 144 PWM widths to six WS2812B LEDs without delaying
  audio interrupts during playback or an update.
- **UART.** We found no TX inversion setting in `hw_uartlin.h` to produce the idle-low WS2812B signal without an external inverter.
- **GPT1.** We found no documented route to host DMA, so the CPU would have to load each PWM width every 1.25 us.
- **Limit.** SWRU626 sections 13 (GPTIMER DMA and DMARW) and 5 (event
  selectors) describe a timer request. The host DMA channel assignments
  in section 11.3.1 and the channel mux register list UART, SPI, I2C,
  SDMMC, SDIO, DCAN, ADC, PDM and HIF. Neither list includes GPTIMER.
  SDK 10.20.00.39 `driverlib/dma.h` likewise stops at UART2, index 12.
  This is a documentation limit. No undocumented route was tried.
- **Cost and choice.** A CPU feeder would have a 1.25 us deadline per bit
  for about 180 us. The [LED bench](led-poc.md) uses SPI0 DMA instead,
  spending 656 bytes of DMEM and reserving the optional external flash bus.
  GPIO19 carries the audio clock, so MOSI uses GPIO29 at 1.8 V.

# Roadmap

| ID | Task | Status |
|---|---|---|
| S1 | Windows simulator, shared LVGL config, first fan UI, `check.ps1` | done (host) |
| F1 | Firmware skeleton for board #2X, 240x240 ST7789 bring-up, DTCM 8-bit DMA path, transport bench | done on board #2X (no panel; visuals pending) |
| F2 | LVGL on the board: port, three transport modes, sysmon stats, same UI as the simulator | done on board #2X (no panel; visuals pending), see `docs/benchmarks.md` |
| V1 | Visual check on a board with the panel: `LCD TEST`, `LCD SRC *`, fan UI in all three `LV MODE`s | done 2026-11-18 on the Adafruit 1.54" (3787): colours/orientation correct with default settings (`docs/hardware.md`) |
| F2b | Profile the fan scene's ~12 ms render (which draw tasks dominate) and cut it | done on board #2X: sweep render -38%, realistic leaves 77% CPU idle (`docs/benchmarks.md`) |
| F3 | Rotary encoder input (EC11 on GPT1 QDEC, LaunchPad buttons as stand-in), interactive fan screen | done on board #2X via console `INPUT` (buttons/EC11 need someone at the board); idle screen 76% CPU free |
| A1 | Asset pack format (LZ4, 34-row bands, wire-order pixels) + host converter via ffmpeg, simulator playback | done (host), see `docs/assets.md` |
| A2 | Board playback: test pack built into flash first, then in PSRAM (+ UART upload); full-screen video direct to panel, animations in LVGL | done on board #2X: 30 FPS video, 0 late frames (`docs/assets.md`) |
| A3 | OTA over Wi-Fi: station join (guest network `Tira`), HTTP POST of a pack into PSRAM, verify, play; PSRAM only (owner 2026-11-17) | done on board #2X: 484 KB/s HTTP upload, 30 FPS playback with Wi-Fi up (`docs/wifi.md`) |
| A4 | Video on the board: 5 s @ 30 FPS full-screen and in-UI animations | done: 30 FPS full-screen and in-UI animation, also with Wi-Fi traffic (`docs/assets.md`, `docs/wifi.md`) |

S1 config follow-up for F2: measure the 64 KiB LVGL pool, Montserrat 14/20/48,
sysmon/observer and complex SW renderer on target; supply tick and memory
placement hooks. Host uses `LV_OS_WINDOWS` (required by the vendored Windows
driver) and host-only keyboard/textarea/buttonmatrix IME dependencies; CC35
uses `LV_OS_NONE` with those widgets disabled. See README for the S1 spec
deviation and headless transport measurement conventions.

## Phase 2 (proposed 2026-11-18)

Phase 1 proved the display path end to end: LVGL at 50–60 FPS with 72–77%
CPU idle, 30 FPS full-screen video, 484 KB/s Wi-Fi pack upload. Phase 2 turns
the POC into the base of the product. Ordered by dependency; sizes are rough.

| ID | Task | Why | Size | Depends on |
|---|---|---|---|---|
| V1 | Visual check on the Adafruit 1.54" panel (owner wiring 2026-11-18): `LCD TEST`, three `LV MODE`s, video, anim; fix MADCTL/offset/inversion defaults | Only thing in phase 1 not seen on a screen | S | — |
| P1 | Pack survives a soft reset: validity header + CRC for the PSRAM pack at `0x60001000` (boot chain only rewrites the first 4 KiB, doom #13) — **done 2026-11-18** (restore 0.6 s / 1.8 s; `docs/assets.md`) | Uploaded content isn't lost on `RESET`/watchdog | S | A3 |
| P2 | Packs survive power-off: single-slot flash store (1.31 MB at 0x0DB000, header written last, built-in fallback), saved before the radio starts via NOINIT handoff + soft reset (doom #7) — **done 2026-11-18** (save 0.5 s, survives power cycle; `docs/assets.md`) | Boot logo / UI art / animations must persist; 4.4 MB video won't fit, ≤1.2 MB packs will | M | P1 |
| W1 | Wi-Fi usability: credentials saved in flash (A/B, before radio start), auto-join at boot, board URL as an on-screen QR (`lv_qrcode`), small upload web page (drag-and-drop a pack from a phone/PC) | No serial cable needed to update content | M | P2 (shares flash store) |
| U1 | Product UI v1 in the simulator: screen set (home, settings, Wi-Fi/update, about), boot animation from the pack, sleep/screensaver, consistent theme; keep F2b's render budget | Real UI instead of the demo | M | V1 |
| U2 | Skins: UI images/icons/backgrounds loaded from the pack (LVGL image descriptors pointing into flash/PSRAM pack data) | Change the look by uploading a pack, no reflash | M | P2, U1 |
| H1 | Backlight PWM on the Adafruit `Lite` pin (a free 3.3 V GPIO) + panel sleep (ST7789 SLPIN/DISPOFF) | Dimming, power | S | V1 |
| H2 | Fan hardware I/O: motor speed output (PWM/tach), heater control, temperature sensor, safety interlocks; a control loop task separate from the UI | The actual dryer fan | L | owner's hardware choices |
| O1 | Firmware OTA over Wi-Fi (SDK `ota=true` dual slots; doom measured a 1.07 MB slot with OTA + PSRAM, our Wi-Fi image is 1.68 MB → needs size cuts or a different layout) | Field updates of the firmware itself | L | P2 layout decisions |
| SIV1 | Standalone AES-128-SIV (RFC 5297) firmware OTA demo: HSM CMAC+CTR backend, UART upload to PSRAM, verify before write, `psa_fwu` A/B install (external requirement, owner 2026-11-24) | The update file must be SIV-encrypted; the chip has no SIV mode — **built 2026-11-24, host-verified, board pending**; `ACCEPT` blocked until the fuse question is settled (`docs/siv-ota.md`) | M | — (standalone image; O1 reuses the core) |
| A5 | Video with audio: pack audio track (PCM/IMA-ADPCM), I2S out to the WeAct PCM5100A (doom pins: BCK 19, LRCK 16, DIN 17), audio-master A/V sync, benchmark (owner request 2026-11-18) — **done 2026-11-18** (all four clips: 0 underruns, 0 late, A/V offset ≤ 28 ms, 60–94% idle; `docs/audio.md`); A5b/A5c: no more hangs; I2S running during a Wi-Fi join wedges until RESET (chip-limits #7), so start audio after the join | Know whether A/V clips are practical | M | A3 |
| F4 | ST7789 window cost: polled-FIFO command bytes instead of 5 DMA round trips per window, window streaming across consecutive bands, `LCD RAW` wire-rate bench (owner request 2026-11-18; HWCSN already on, so the 89% `LCD BENCH` figure is mostly the un-overlapped first-band render) — **done 2026-11-18** (raw wire 98.9% in all modes, window 25 µs / continued 4 µs, full-scene LVGL 37.4→39.3 FPS (dmem16 35.2→39.0), av_motion idle 61→65%; `docs/benchmarks.md`) | Cheaper video/LVGL bands, a clean wire-rate number | S | — |
| M1 | Hardware characterization: per-task CPU, live RAM per region (heap/pool/stacks/buffers), frame-time percentiles and missed refreshes, SPI/I2S utilisation, `SYS LOG` stream, `tools/perfrun.py` scenario matrix → `docs/hardware-profile.md` (owner request 2026-11-18) — **done 2026-11-19** (board #2X: full scene SPI-bound at ~38 FPS with 60% idle; fan sweep CPU-bound 33% idle at 56.7 FPS; A/V 0 late, audio 5.6% CPU; DMEM 36 KB free; `sys_log` 0.25% CPU; `docs/hardware-profile.md`) | Know how the chip handles the load | M | F4 |
| FR1 | Validate flash writes while the radio runs (doom #7 was never observed, only inferred): opt-in `FLASH STRESS` build, stock-HIF variant switch, `tools/radioload.py`, board test matrix → `docs/flash-radio.md` (owner request 2026-11-19) — **done 2026-11-20** (no corruption or disconnect in ~4,800 erase/program/verify cycles with the radio up; cost is 26-46 ms of masked IRQs per sector erase; stock HIF stalls flash calls up to 280 ms, so keep the CPU bounce; production stays boot-only until M1c + an A/V+upload run; `docs/flash-radio.md`, chip-limits #8) | Save without reset, if safe; know the masked-IRQ cost | M | P2 |
| M1b | LCD DMA completion lost under Wi-Fi load: bounded waits, register snapshot, recovery, console independent of LVGL — **done 2026-11-20** (board: console survives 1 MB/s UDP; snapshot shows both LCD DMA channels aborted mid-job; predates F4; chip-limits #9) | No hidden hang under Wi-Fi load | S | M1 |
| M1c | Find who aborts the LCD DMA channels (chip-limits #9): SDK callback-status counters, first and last timeout snapshots, runtime `LCD DMA PRIO`, opt-in `CC35_DMA_TRACE` monitor tracer, probe ABORT-only watch (`tools/dma_abort_watch.py`) — **done 2026-11-20** (the writer is the SDK SPI RX-overflow cancel, `SPIWFF3DMA_hwiFxn -> transferCancel`, interrupting the Wi-Fi `transport` task in `wifi_hif_read`; `LCD DMA PRIO lcd` gave 0 cancels and 0 timeouts in 120 s of 1 MB/s UDP vs 4 and a latch without it; the monitor tracer can't run on CC35xx (debug authentication); `docs/m1c-dma-abort.md`) | Evidence before a fix | M | M1b |
| M1d | TX-only LCD DMA (`docs/software-limitations.md` #6): pixel jobs drive only the TX channel, no RX DMA and no RX-overflow cancel; `CC35_LCD_DMA_SDK=1` keeps the SDK path for A/B; LCD DMA priority on by default — **done 2026-11-20** (board #2X: wire 99.4%; 10 min LVGL + 1 MB/s UDP with 0 timeouts/cancels, priority off and on; uploads 684 KB/s vs 658 on the SDK path; -16 KB DMEM; FR1 row 3 (uploads + flash stress) clean; A/V + flash stress underruns audio (erase 47.6 ms > ~46 ms I2S ring), so runtime saves need an audio-idle guard; `docs/flash-radio.md`) | LCD and Wi-Fi coexist by design | M | M1c |
| X1 | External SPI NOR flash on its own bus: SPI0 on VIO2 GPIO26-29 (1.8 V Winbond W25Q12PWSSIM tested; W25Q256JWFIM next), driver with JEDEC/SFDP, `XF` console, read/program/erase bench, SPI0-reset guard against the SDK's SPI1 flush, flash RX in the second DMA priority slot — **done on board #2X 2026-11-22, radio-load step pending** (W25Q12PWSSIM: `jedec=ef8018` 16 MiB sfdp=1; `XF TEST 0 65536` errors=0 at 1/10/20/40 MHz; read bench 40 MHz 3,396 kB/s to DTCM, 2,236 kB/s to PSRAM; bench during `ASSET PLAY v_motion 30`: video 30.000 fps late=0, flash 3,266/2,334 kB/s, 0 LCD timeouts, retries/failed 0; Wi-Fi+UDP step not run (no credentials on the test PC); `docs/x1-board-results.md`. No-chip check: `XF PROBE present=0 jedec=000000`, `XF INFO`/`BENCH` give `error=absent`, `LCD DMA SLOTS first=0 second=5`, fan scene 61.1 fps errors=0, `ASSET PLAY v_motion 5` 29.999 fps late=0, 0 LCD timeouts; `check.ps1` and all four firmware variants build with 0 warnings; default vs `CC35_XFLASH=0`: +7,780 B image, +1,436 B DTCM (11,926 B free), +7,168 B DMEM (45,395 B free); `docs/firmware.md`, `docs/memory-map.md`) | Video packs larger than the 1.31 MB internal store; load the next clip while one plays | M | — |
| X2 | Video packs on the external flash, no Wi-Fi: UART upload straight to it (envelope committed last), long VIDEO entries (≤18,000 frames), streaming playback through a PSRAM frame-slot ring filled by a low-priority producer on SPI0; internal/PSRAM sources unchanged — spec `docs/tasks/X2.md` — **implemented offline 2026-11-22, board pending** (host tests: envelope/commit order/interrupt sweep, windowed validation, ring vs mapped decoder, long VIDEO limits; PSRAM pack capacity 8,056,768 -> 7,008,192 B for the 1 MiB ring, `CC35_XFLASH=0` unchanged; test packs `x2_m15/m20/m30` = 11,716,034 / 11,260,004 / 10,625,664 B; `docs/assets.md` X2, `docs/firmware.md` X2 procedure) | Long detailed videos (16 MB ≈ 18 s at 15 fps detailed), persistent, no masked-IRQ erases | M | X1 |
| X2w | Wi-Fi (`packpush`/HTTP) upload straight to the external flash store | Faster uploads (~16 MB in about a minute) | S | X2 |
| X3 | Prefetch the next clip into PSRAM from the external flash during playback, on the separate bus | Seamless clip changes at full LCD rate | M | X2 |
| Q1 | Move the EC11/QDEC to VIO2 (GPT1 ch0 GPIO31 with R26 fitted, ch1 GPIO32 or GPIO30; `docs/spi-pinmux.md` §6), freeing GPIO10/11 (owner decision 2026-11-21) | Frees 3.3 V pins | S | owner wiring |
| H2a | Fan bench: 3-wire fan, MOSFET PWM speed control, tach read by GPT hardware period capture (no CPU per pulse), closed-loop RPM, on-screen RPM (owner request 2026-11-18) | Real data for the UI; first step of H2 | M | owner's fan/MOSFET/wiring answers |
| C1 | Natural-video codec (MJPEG via LVGL's TJPGD) only if camera-like clips are needed: LZ4 gives 63% on detailed content (5 s @ 30 FPS = 11 MB) | Optional | M | owner decision |

Suggested order: V1 → P1 → P2 → W1 → U1 → U2/H1, with H2 as soon as the
fan's hardware is chosen. O1 and C1 only on demand.

Open questions for the owner:
1. H2 hardware: motor type (DC brushed / BLDC with its own driver / AC), heater (relay/triac/MOSFET), temperature sensor (NTC/thermocouple/digital), any safety cutoffs. Should safety-critical control live on the CC35 or on a separate small MCU?
2. Input on the product: one EC11 knob (F3), touch, or buttons?
3. Content: is "≤1.2 MB of persistent animations + larger clips streamed into PSRAM on demand" enough, or must long video persist (→ external flash/SD, or C1)?
4. Firmware OTA (O1): needed for this project, or is cable flashing fine?

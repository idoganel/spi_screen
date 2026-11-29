# Dyson CC3551 demo: architecture and plan

Status: DRAFT v1. Companion to [benchmark-spec.md](benchmark-spec.md) (what we test and why). This file says how the demo is built, in what order, what we measure, and what can go wrong.

Base code: `spi_screen-master/` (LVGL 9.6 on ST7789, LZ4 asset packs, I2S audio, Wi-Fi pack upload, flash store, FR1 flash-stress tool). Board: LP-EM-CC35X1ET, 4 MB internal flash, 8 MB PSRAM, 160 MHz M33. Numbers quoted from spi_screen are its measurements on this board, not ours, and we re-run them (task D0).

**Out of scope here:** the OTA transport, AES-128-SIV / HSM decrypt and the flash commit path. Another agent owns them. Section 9 defines the interface where their code plugs in.

## 1. Demo in one paragraph

The device sits on a low-power analog watch face. Any button click wakes it to the fan screen, which drives a real 4-wire PWM fan and shows speed and RPM. A short press of BTN-2 plays an LZ4-compressed 240x240 video. A long press of BTN-2 toggles a melody, which also plays during video. After 15 s without input the device returns to the watch face. In the background, Wi-Fi stays joined so an OTA can replace the video assets while all of this runs.

## 2. Screens and states

| State | Display | CPU / power intent | Fan | Audio |
|---|---|---|---|---|
| WATCH | Analog clock, backlight dimmed | Lowest: LVGL redraws hands at 1 Hz, otherwise idle | Keeps its last speed (a stopped fan is a setting, not a state) | Melody allowed |
| FAN | Fan screen: speed, mode, RPM | Normal: 50-60 fps UI capability, redraw only on change | Set by NAV | Melody allowed |
| VIDEO | Full-screen video, LVGL paused | Decode + SPI at 30 fps | Unchanged, runs in hardware | Melody allowed |

Only two real screens exist (WATCH, FAN). VIDEO is a full-screen playback mode entered from FAN. A hidden status overlay (CPU, fps, OTA progress) is available through the console, not the buttons, so the demo stays simple.

```
        any click                     BTN2 short
WATCH ───────────────► FAN ─────────────────────► VIDEO
  ▲                     │ ▲                         │
  │  BTN1 long, or      │ └── any click, or ────────┘
  └── 15 s idle ────────┘     end of clip
```

### 2.1 Button map

BTN-1 = NAV (GPIO2, active high), BTN-2 = FUNC (GPIO36). Long press = held 600 ms or more (existing threshold).

| State | BTN-1 short | BTN-1 long | BTN-2 short | BTN-2 long |
|---|---|---|---|---|
| WATCH | Wake to FAN (click is consumed) | Wake to FAN | Wake to FAN | Toggle melody, stay in WATCH |
| FAN | Next fan speed (off / low / med / high, wraps) | Back to WATCH | Play video | Toggle melody |
| VIDEO | Stop video, back to FAN | Stop video, back to WATCH | Stop video, back to FAN | Toggle melody, video keeps playing |

This map replaces the NAV/FUNC rows in section 2.1 of the spec. Open: do you want a separate mode button (fan modes) or is speed alone enough for the demo.

## 3. Software architecture

Reuse the spi_screen split. `ui/` stays LVGL-only so the same code runs in its Windows simulator.

```
 ┌─────────────────────────── ui/ (shared, simulator-testable) ───────────────────────────┐
 │  ui_watch.c   analog face + hands            ui_fan.c    (existing, add NAV hints)      │
 │  ui_app.c     STATE MACHINE: WATCH/FAN/VIDEO, idle timer, button map, transitions        │
 └──────────────▲──────────────────────────────────────────────────────────▲───────────────┘
                │ events (btn_event_t, time, rpm)                           │ commands
 ┌──────────────┴──────────── platform/cc35xx/ and firmware/cc35xx/ ───────┴───────────────┐
 │ input task      debounce, short/long, 2 buttons ──► event queue                        │
 │ lvgl task       render, flush to ST7789 over SPI1 DMA                                   │
 │ video player    asset_playback (decode to DTCM bands), pauses LVGL while playing         │
 │ audio task      melody synth ──► DMEM ring ──► I2S pointer DMA ──► PCM5100A             │
 │ fan driver      GPT PWM out + GPT capture for tach, RPM filter, no CPU per pulse         │
 │ clock           RTC-based time of day (set over console/Wi-Fi)                           │
 │ power           watch/active profile: backlight, panel sleep, LVGL rate                  │
 │ wifi + http     join at boot, pack upload (existing), OTA hook (other agent)             │
 │ sys / perfrun   counters, SYS LOG, scenario runner (existing, extended)                  │
 └──────────────────────────────────────────────────────────────────────────────────────────┘
```

### 3.1 Changes needed in the base code

| Area | Today in spi_screen | Change |
|---|---|---|
| Input | Short press = encoder step, long press = click, one logical input | Emit typed events: `{button, short/long}` for both buttons. Keep `INPUT` console command so scripted runs inject the same events. |
| UI | One fan screen with focus rotation (speed, mode, heat) | App state machine, watch screen, idle timer, NAV speed stepping |
| Video | `ASSET PLAY` is a blocking console command that pauses LVGL | Start and stop from the UI state machine. Stop on any click. Return to FAN and invalidate the screen. |
| Audio | A/V player uses audio as master clock and limits clips to 5 s | Add an independent melody source (synth, note table), so video pacing does not depend on audio. See 5.3. |
| Fan | None (H2a planned, 3-wire) | New PWM + tach driver for a 4-wire fan |
| Time | None | Time of day from RTC, set by console command (SNTP optional) |
| Power | No backlight control (Lite pin pulled high), no panel sleep | Backlight PWM (needs wiring) and ST7789 SLPIN/DISPOFF, see D6 |

## 4. Data paths

### 4.1 Video (stream mode, "P2", the baseline)

```
internal flash pack (XIP, read-only) ──CPU──► LZ4 decode ──► DTCM band A/B (34 rows, wire order)
                                                                  │ SPI1 DMA, 8-bit frames, 40 MHz
                                                                  ▼
                                                              ST7789
```
Decode of band n+1 overlaps DMA of band n. SKIP bands are neither decoded nor sent. Host DMA cannot read flash or PSRAM, so decode output must land in DTCM or DMEM. spi_screen measured 30 fps, 0 late frames, for graphics-like content: decode 10.4 ms and SPI wait 13 ms per frame (overlapped), and 26 ms decode for camera-like content.

### 4.2 Video (preload mode, "P1", the comparison)

```
flash pack ──CPU──► LZ4 decode ──► PSRAM frame store (raw RGB565, 115,200 B/frame)   [at button press]
PSRAM frame ──CPU copy──► DTCM band ──► SPI1 DMA ──► ST7789                           [each frame]
```
This is new code. It trades a start delay (decode the whole clip) for a cheaper per-frame cost, and takes PSRAM away from OTA staging. Budget: PSRAM is about 8.05 MB with Wi-Fi up. Reserving 1.4 MB for the OTA stage leaves about 6.6 MB, so a clip of at most about 50 frames (1.7 s at 30 fps). Longer clips only work in stream mode.

### 4.3 Audio

```
note table (hz, ms) ──audio task──► synth ──► 4 x 256-frame DMEM ring (4 KB, 23-46 ms) ──► I2S DMA ──► PCM5100A
   ▲
   └── set by console (UART) or HTTP (Wi-Fi) command
```
The ring holds 23-46 ms of audio. Anything that blocks the audio task or masks interrupts for longer causes an underrun, and repeated underruns latch the audio into a failed state until reset (chip limit 7). Start audio only after Wi-Fi has joined.

### 4.4 Fan

```
GPT timer (PWM, about 25 kHz) ──► fan PWM wire (4-wire fan, 12 V from its own supply)
fan tach wire (open collector, pulled up) ──► GPT capture (period) ──► RPM = 60 / (pulses_per_rev * period)
```
No CPU work per pulse. The task samples the capture register at 10 Hz and filters. Target: RPM stays within 2% of setpoint during OTA and video. Fan model, PWM frequency and tach pulses per revolution come from the Delta datasheet (open question 1). Use a 3.3 V (VIO1) pad, not VIO2 (1.8 V).

### 4.5 Input

`GPIO2/GPIO36 ──► input task (debounce, 600 ms long-press) ──► event queue (16) ──► ui_app state machine`. Scripted runs inject the same events through the `INPUT` command, and a GPIO-driven fixture (second board or signal generator) tests the physical path.

### 4.6 OTA paths (two exist, neither is the demo path yet)

The OTA code brought in from the other agent (SIV1/SIV2, `spi_screen/firmware/siv_demo/`, `docs/siv-ota.md`) is a **separate, standalone firmware image**, not part of the product image. Its data path is:

```
host PC ──UART 115200, 1,036 B frames, stop-and-wait──► 1 chunk (4/8/16 KB) in DMEM
   ──► HSM: AES-CMAC (S2V) + AES-CTR  = AES-SIV verify/decrypt ──► psa_fwu_write ──► inactive firmware slot (vendor slot A/B)
   ──► trial boot ──► SIV ACCEPT ──► commit (BL2)
```
It updates **firmware**, over **UART**, with no Wi-Fi, no LCD, no audio and no video, and it uses the Toolbox OTA map (two 1.1 MB vendor slots), not the product's flash map. **Nothing in it has run on a board.**

The path we need for the demo is different: new **video assets**, delivered over **Wi-Fi**, while the UI runs.

```
Wi-Fi HTTP ──► (PSRAM or direct) ──► per-chunk AES-SIV verify (HSM) ──► asset store in flash (XMEM erase/program) ──► new pack used on next play
```
This path does not exist yet. It combines the existing Wi-Fi pack upload and flash store (spi_screen P1/P2, 1.31 MB store) with the SIV2 chunk container and engine. The SIV2 engine (`core/siv_container`, `core/siv_update`, `core/siv.c`) is portable C with a pluggable "sink" (`siv_fwu` function table), so a sink that writes to the asset store instead of `psa_fwu` is the natural integration point. See section 9.

## 5. Findings the design depends on

### 5.1 Flash writes during Wi-Fi: a flagged risk, to be retested

The rule "no flash writes while the radio runs" is an inference from doom_cc35 (chip-limits #7), not an observed failure. spi_screen's FR1 tested it and did not confirm it:

- About 4,800 erase/program/verify cycles with Wi-Fi up: 0 data errors, 0 driver errors, 0 disconnects, with 1 MB/s receive load, HTTP polling and ping.
- TI's OTA example writes into flash while connected.
- What does cost: each sector erase runs with interrupts masked for 26-31 ms on average and up to about 47 ms (up to 60 ms with LVGL running). That is longer than one 33 ms frame. In the stock SDK HIF path flash calls also stall up to 280 ms behind Wi-Fi jobs; the default CPU-bounce HIF avoids that.
- The real failure was audio: the worst erase (47.6 ms) exceeds the 46 ms I2S ring, so A/V plus an erase underruns and latches audio failure.
- Read this as an SDK and tuning problem (masked-interrupt erase, small ring), not a hardware conflict. Two questions remain for TI: does the radio core read the same flash at runtime, and what is the part's worst-case sector erase time.

Our position: **retest it, don't inherit the rule.** Experiment E1-E8 in spec section 10.1 does that in our configuration, with mitigations (one sector at a time, pre-erase while idle, larger ring).

### 5.2 Other limits we inherit

| Limit | Effect on the demo |
|---|---|
| Host DMA cannot read flash or PSRAM | Video always passes through DTCM/DMEM bands. LVGL images and decoded frames cost a CPU copy. |
| 16-bit SPI DMA from DTCM is broken | Keep 8-bit frames from DTCM (the existing `dtcm8s` mode) |
| Full-screen redraw is SPI-bound (about 38 fps ceiling, 23 ms per frame on the wire) | 30 fps full-screen video fits, with little margin. Fan and watch screens redraw small regions only. |
| Free RAM is small: DMEM about 36 KB, DTCM about 14 KB in the Wi-Fi build | Watch face is drawn from LVGL primitives, not big image assets. New buffers need a DMEM budget line. |
| Pack store in internal flash is 1.31 MB | About 4.8 s of graphics-like 30 fps video (9 KB/frame). Camera-like content (about 59 KB/frame at 30 fps) does not fit. Assets must be UI/animation style, or short. |
| Audio entries in packs are limited to 5 s / 150 frames | Not a problem for a synthesized melody. |
| I2S started before a Wi-Fi join wedges until reset | Boot order: Wi-Fi join, then audio. |
| Pack upload pauses LVGL and interrupts video by design | OTA under live UI needs a changed ownership model, owned jointly with the OTA agent (section 9). |
| Long press currently also clicks on release | Define long press as an event on the hold threshold, so BTN-2 long doesn't also fire a short. |

### 5.3 Audio independent from video

`asset_av` makes audio the master clock and skips video frames to follow it. We want the opposite: video paced by its own timer, melody running alongside from a separate source, no clip-linked audio. This is the main change to the audio path (task D5) and needs the existing 100 ms audio watchdog and recovery logic kept as is.

## 6. Task list

Size: S under 1 day, M 1-3 days, L more. Order follows dependencies. Items marked sim can be done without the board.

### 6.0 Status (2026-11-25, end of day)

All of this was done by agents on this PC. Everything below is **host-verified only**; nothing has run on the board. Task specs are in `spi_screen/docs/tasks/` (D1, D2, D8, T0, T1).

| ID | Status | Verified how | Not verified |
|---|---|---|---|
| T0 (new) | Done. LLVM-MinGW + CMake + Ninja host build, `scripts/check-mingw.ps1`, 35/35 tests pass in Release | Release run with no other builds running | MSVC path (`check.ps1`) was edited but never run here; Debug re-run after the last edits |
| T1 (new) | Done. Firmware builds, signs and passes `fw_audit.py` from the repo path with spaces (about 25 min per build) | Wi-Fi build: signed image 1,731,052 B, app slot headroom 75,284 B, DMEM free 41,203 B, DTCM free 11,878 B | `CC35_WIFI=0` variant not built; rebuild with all current edits pending |
| D1 | Done in code. Typed NAV/FUNC short and long events, console `INPUT NAV\|FUNC SHORT\|LONG`, test `input_btn_events` | Host tests; compiled into the firmware build above | Real button behavior and pins on the board (GPIO2, GPIO36 per the docs) |
| D2 / D3 | Done in simulator. `ui_app` state machine (WATCH / FAN / VIDEO), analog watch face, 15 s idle timer, simulator scene with scripted events | 35/35 tests, screenshots reviewed (watch, fan, video placeholder, slide) | The firmware does not yet call `ui_app_init` (glue in `lvport.c` is not written). Firmware compile of the new `ui/` files. MSVC `/W4`. |
| D8 | Done. `tools/demo_clips.py`, 7 packs under the 1,310,656 B store, size table in `docs/demo-assets.md` | Sizes from `assetpack info`, decode times on the MinGW simulator | Looks of the clips (not reviewed by us), board decode times |
| D0 | Not started on the board | | |
| D4, D5, D6, D7, D9, D10, O0-O5 | Not started | | |

What the first results tell us:
- **Host timing vs CPU budget:** the watch screen costs about 13 µs per 16 ms tick on the host, with one tiny redraw per second (10 render events in 10 simulated seconds). The fan to watch slide is 5 frames, worst frame about 5 ms on the host. These are host numbers, and the board will be slower.
- **Detailed video does not fit the store:** camera-like content costs 51-53 KB per frame, so the 1.31 MB store holds about 25 frames (under 1 s). Graphics-like content (11 KB per frame) holds 2 s with room to spare.
- **Memory is tighter than the earlier doc figures:** the signed image grew by about 23 KB versus the older baseline, and slot headroom is 75,284 B against a 65,536 B audit floor (about 9.7 KB of margin). DMEM free is 41 KB. Every new buffer needs a budget line (risk R9).
- **Build time:** a firmware build takes about 25 minutes because the makefile recompiles every object each time. Plan builds, and do not rebuild for small edits unless needed.

**Update, later the same day:** the firmware glue landed (opt-in scene `LV SCENE app`, console `APP`, hooks in `platform/cc35xx/demo_app.c` that only count calls; the real video, melody and fan drivers are still D7, D5, D4). The firmware builds clean (0 warnings, audit passed, signed image 1,735,772 B, app slot headroom 70,564 B, risk R16). The board handoff for 2026-11-26 is `spi_screen/docs/tasks/BOARD-DAY1-handoff.md`.

**Next steps, in order:** (1) D7 video, D5 melody and D4 fan drivers behind the existing hooks, (2) O0 and O1 on the board (tomorrow, see the handoff), (3) D4 fan driver once the Delta fan model is known, (4) D5 melody and D7 video integration.

| ID | Task | Depends on | Size | Done when |
|---|---|---|---|---|
| D0 | Import and baseline: build spi_screen here (host + firmware), flash the board, reproduce: fan UI fps/CPU, `ASSET PLAY` 30 fps, `AUDIO TONE`, Wi-Fi join, `FLASH STRESS` | none | M | Our numbers match the doc within noise, or differences are noted. Toolchain paths fixed for this machine. |
| D1 | Two-button input: typed short/long events for BTN-1 (GPIO2) and BTN-2 (GPIO36), hold threshold event, console injection kept | D0 | S | Scripted and physical presses give identical events. 0 missed or doubled events in a 200-press test. |
| D2 | UI state machine (`ui_app`): WATCH/FAN/VIDEO, button map 2.1, 15 s idle timer. Simulator first | D1 | M | Simulator walks every transition in the table. Unit tests for the table. sim |
| D3 | Watch screen: analog face, hands from RTC, minimal redraw (dirty rectangles of the hands) | D2 | M | Renders in simulator. Redraw cost per second measured. sim |
| D4 | Fan driver: 4-wire PWM + GPT tach, RPM filter, `FAN` console commands, wiring and level notes | D0, fan datasheet | M | Setpoint 0-100% gives matching RPM within 2% of a handheld tachometer or scope. |
| D5 | Melody source: note-table synth into the existing I2S ring, console and HTTP commands to set the melody, independent from video | D0 | M | Melody plays alone and during `ASSET PLAY`, 0 underruns over 10 min. |
| D6 | Low-power watch profile: backlight PWM (needs the Lite pin wired), ST7789 SLPIN/DISPOFF, 1 Hz LVGL, power measurement setup | D3 | M | Measured current in WATCH vs FAN vs VIDEO recorded. Wake time recorded. |
| D7 | Video integration: start/stop from the state machine, return to FAN, stream mode (P2) first, then preload mode (P1) | D2 | M | Button-to-first-frame latency recorded. 30 fps, 0 late, in both modes. |
| D8 | Assets: build our own test clips (graphics-like and detailed) with `assetpack.py`, sizes that fit the 1.31 MB store | D0 | S | Clip table with size, compression ratio, decode time per frame. |
| D9 | Measurement harness: scenario runner for B1-T2 with scripted button sequences, fan RPM logging, one CSV per run. Extend `perfrun.py` | D1, D4, D5, D7 | M | One command runs a scenario and produces a report with all section 7 metrics. |
| D10 | Flash-write experiment E1-E8 (spec 10.1), first with `FLASH STRESS` as a stand-in writer, then with the OTA agent's code | D9 | M | Result table per step, and a written conclusion on whether the limit is SDK code or hardware. |
| D11 | OTA integration: split into O0-O5 in section 9.4 (board bring-up of the SIV demo, I2S/HSM test, asset-store sink, Wi-Fi to SIV path, HSM in the product image, flash-write experiment with real OTA). The OTA code is untested and is a firmware updater, so this is larger than first planned. | D9, O0-O5 | L | T1 and T2 run end to end. |
| D12 | Full matrix (B1, B2, B3, T1, T2, P1/P2), 3 runs each, report, extrapolation to 11-12 MB | D10, D11 | M | Report with pass/fail against spec section 6. |

Suggested path: D0 first. D1 to D3 and D8 can proceed in the simulator in parallel with D4 (fan hardware), then D5, D7, D6, D9, D10. The OTA track (O0, O1 first) can start as soon as the board is free, since O0 is just following the OTA agent's own handoff, and its results (HSM speed, I2S conflict) decide the shape of the rest.

## 7. Measurements

Existing means spi_screen already provides it; we still re-run it.

| Metric | Source | Status |
|---|---|---|
| CPU idle %, per-task CPU | `SYS CPU` / `SYS LOG` | Existing |
| LVGL fps, frame time p50/p95/max, missed refresh | `SYS STATS` | Existing |
| Video: achieved fps, late frames, decode avg/max, SPI wait | `ASSET PLAY` report | Existing |
| Decode time per frame vs content | `ASSET PLAY`, own clips | Existing, new clips |
| Audio underruns, recoveries, errors | `AUDIO STATUS` | Existing |
| Wi-Fi throughput, HTTP latency, ping loss | `tools/radioload.py`, `packpush.py` | Existing |
| Erase and write time avg/max and histogram, disconnects | `FLASH STRESS` DONE line | Existing |
| RAM: static and live per region, stack minima | `SYS MEM` | Existing |
| Button-to-screen and button-to-first-frame latency | Timestamps at the GPIO event and at the first SPI window write, printed per press | New |
| Missed or doubled button events | Scripted presses vs handled count | New |
| Fan RPM min/avg/max and deviation from setpoint, during idle, video, OTA | GPT capture log | New |
| PWM jitter or glitch | Scope or logic analyzer capture, once per scenario | New (external instrument) |
| Current draw per state (WATCH, FAN, VIDEO, Wi-Fi idle) | External ammeter or power analyzer on the LaunchPad supply | New (external instrument) |
| PSRAM bandwidth | Bytes moved per second by decode, copy and OTA, from counters | New |
| Longest flash stall seen by UI, video and audio during erase | Per-erase frame gap and underrun count correlated with the FLASH STRESS timestamps | New |
| OTA time vs size, extrapolated to 11-12 MB | OTA agent's timestamps, at three sizes | Pending OTA code |

Each scenario is run at least 3 times and the worst run is reported. Pass criteria are in spec section 6. Add a power line there once D6 gives us a baseline, since Dyson gave no target.

## 8. Risks

| # | Risk | Likelihood | Impact | Mitigation |
|---|---|---|---|---|
| R1 | Live flash erase stalls video and audio beyond one frame / one ring | High (measured 47 ms vs 33 ms and 46 ms) | T1/T2 fail the "zero drops" criterion | Experiment E5-E7: per-sector erase with yields, pre-erase while idle, larger ring. If still failing, report the stall figures and ask TI. |
| R2 | Audio failure latches (needs reset) after an underrun or a Wi-Fi join | Medium | Melody dead until reset | Join first, audio after. Keep the existing watchdog. Avoid erases during melody unless E7 passes. |
| R3 | Video content too large for the 1.31 MB store | High for camera-like clips | Cannot show Dyson-like footage | Use UI-style clips. State the limit. Ask Dyson for real assets and compare. |
| R4 | P1 preload crowds out OTA staging in PSRAM | Medium | OTA or clip length limited | Cap preload at about 50 frames, report P1 as a comparison only. |
| R5 | Extra new code (typed input, watch face, fan driver, independent melody) hides regressions in the proven base | Medium | Wrong baseline numbers | Run D0 baseline first, re-run it after each task, keep spi_screen's host tests green. |
| R6 | Low-power watch mode not really low power with Wi-Fi joined and the radio subsystem active | Medium | Power claim not credible | Measure first, report WATCH with Wi-Fi on and off separately. Do not claim a number before D6. |
| R7 | Backlight and panel sleep need hardware changes (Lite pin wiring) | Medium | WATCH only dims in software | Wire Lite to a free VIO1 pad, or accept panel sleep without backlight control for the first run. |
| R8 | Fan needs a 12 V supply, a level fit for PWM/tach, and the right pad (3.3 V pads only) | Medium | Delay in D4 | Get datasheet and wiring before D4. Use a free VIO1 pad (GPIO3/4 are ADC-buffered, GPIO10/11 are free once the encoder moves). Pin mux for the GPT pads is not verified here. |
| R9 | DMEM and DTCM are nearly full | Medium | New buffers don't fit | Primitives-only watch face, budget line per new buffer, `memmap` check after each task. |
| R10 | Long-press handling double-fires or lags | Low | Bad demo feel | D1 tests with 200 scripted presses and a GPIO fixture. |
| R11 | OTA code is untested on hardware, updates firmware over UART in a standalone image, and does not fit the product flash map | Certain (read from its docs) | Integration (O2-O5) is larger than planned; OTA numbers are unknown until O0 | Board bring-up O0 first. Use stand-ins and label them. Section 9. |
| R13 | HSM and I2S may not work together (SDK comment, errata SYS_211 from another chip, untested here) | Unknown | Audio during OTA verify (T2) could fail by design | I2S1 test (O1) before designing T2. If confirmed, mute audio during verify or verify between bursts, and report it. |
| R16 | App slot flash headroom is nearly used: 70,564 B free against the 65,536 B audit floor (about 5 KB margin) after the demo glue. Real video, melody and fan drivers, and linking the HSM and SIV code (R14), each need flash. | High | Next feature fails the audit or does not link | Check headroom after every task. Candidates: raise the audit floor knowingly, drop unused Montserrat sizes or LVGL features, or move to the 16 MB board slot map. Decide before D5 and O4. |
| R14 | Linking the HSM and SIV into the product image conflicts with the Wi-Fi crypto library or exhausts DMEM (about 36 KB free, SIV needs about 50 KB) | Medium | O4 blocked | Check early in O4. Fallback: build the benchmark without Wi-Fi crypto, or reduce the chunk buffer to 4 KB. |
| R15 | Erase of the pack store while the old pack is in use | Medium | Video from a half-erased pack | Stop playback and fall back to the built-in pack during the update, then switch. Measure the pause. |
| R12 | spi_screen board results are from another board and panel (Adafruit 1.54") | Low | Our numbers differ | D0 reproduces them. |

## 9. OTA: what arrived, what is missing, how it plugs in

### 9.1 What the OTA code is (read from `spi_screen/docs/siv-ota.md`, SIV2, I2S1)

| Item | Fact |
|---|---|
| Scope | Firmware update of a standalone demo image (`firmware/siv_demo/`), not the product firmware |
| Format | `SIV2`: 64-byte header plus chunks of 4, 8 or 16 KB. Each chunk is its own AES-128-SIV message (RFC 5297, 32-byte key). Header and chunk index are authenticated data, so reorder, duplicate, truncate and splice are rejected. |
| Crypto | HSM hardware AES-CMAC and AES-CTR (software backend also exists). The chip has no native SIV mode. |
| Order | Verify a chunk in DMEM, then write it. No unverified byte reaches flash. Nothing is installed before the last chunk verifies. |
| Memory | RAM use does not depend on file size: one chunk buffer (up to 16 KB) plus about 33 KB HSM workspace, all in DMEM. No PSRAM. |
| Transport | UART only, 115,200 baud, stop-and-wait. About 95 s per MB, so about 11 min for 6.7 MB. |
| Commit | `psa_fwu` A/B slots, trial boot, `SIV ACCEPT` / `SIV REJECT`. Accept is enabled with same-major and rollback-off guards. Fuses are read before and after on the first board commit. |
| Flash map | The Toolbox OTA map: two vendor slots of 1,118,208 B each. This is **not** the product flash map (stored pack at 0x0DB000, app at 0x245000). Flashing the demo erases the product's asset pack and Wi-Fi settings. |
| Status | Host-tested only. Board results are all "pending". |
| Related test | I2S1: an opt-in test that plays a tone while the HSM works, to check an SDK comment that I2S must not run during HSM use. Built, host-verified, board pending. Needs Wi-Fi off. |

### 9.2 Gaps between this code and our demo

| # | Gap | Consequence |
|---|---|---|
| G1 | **Wrong payload.** It updates a signed firmware image through `psa_fwu`. Dyson's OTA mostly changes video assets. | We need a second sink that writes verified chunks into the asset store, not a firmware slot. The portable engine supports this (`siv_fwu` function table). |
| G2 | **Wrong transport.** UART at 115,200 baud. Dyson's flow is download over Wi-Fi. | Wi-Fi to chunk path is new: the HTTP upload code exists (A3, 484-730 KB/s) but streams into PSRAM, not into the SIV engine. |
| G3 | **Separate image.** The product firmware has no HSM or SIV code. | We must link the SIV core and HSM driver into the product image. The I2S1 work found the product's Wi-Fi build already links a crypto library (`secure_drivers_cc35xx_mbedtls.a`), so duplicate-driver conflicts are possible. |
| G4 | **Different flash map.** | For the benchmark we need the product map (pack store, app slot). A firmware OTA into a vendor slot is a different feature that the product map does not have (spi_screen's roadmap O1 notes the Wi-Fi image of 1.69 MB does not fit a 1.07 MB OTA slot). |
| G5 | **Untested on hardware.** | All timing, HSM throughput and slot behavior in the doc are estimates. The benchmark cannot quote them yet. |
| G6 | **HSM and I2S may conflict** (SDK comment, errata SYS_211, which TI's errata list does not show for this chip). | If real, audio cannot play during a verify, which hits T2 directly. I2S1 exists to answer this and is not run yet. |
| G7 | **Verify cost unknown on the product CPU.** HSM does AES in hardware, but the HSM calls may mask interrupts or block. | Need a measurement of CPU use and stall length per chunk during video and audio. |

### 9.3 Interface the benchmark needs from the OTA path

| Item | Requirement |
|---|---|
| Start | A console command or call that starts an update of a given size and returns at once |
| Progress | Counters for bytes received, bytes verified, bytes committed, readable without blocking |
| Done | Success or error code, plus timestamps: start, end of download, end of verify, end of commit |
| Per-chunk log | Verify time, flash time, and longest stall per chunk (the SIV demo already prints a `SIV DATA update` summary with these) |
| Priority | OTA workers below audio and LVGL (the FR1 stress worker runs at priority 0) |
| Flash policy | All erases and writes go through one function that can apply a policy: one sector per call, optional yield or gap, optional "idle only", optional pre-erase. This is where experiments E5-E7 plug in. |
| Ownership | Playback and UI keep running while data arrives. Only the final switch to the new asset pack may pause them, and that pause is measured. |
| Chunk size | Use 4 KB chunks for the live test, so one chunk matches one flash sector and the longest masked interval stays at one erase. Compare with 16 KB. |

### 9.4 Proposed plan for the OTA part (D11 is split)

| ID | Task | Depends on | Size | Done when |
|---|---|---|---|---|
| O0 | Board bring-up of the standalone SIV demo, exactly as its own handoff says (KAT, BENCH, verify, install, rollback). Before this, every OTA number is an estimate. Note that flashing it wipes the product pack, so keep a copy. | OTA code | M | KAT passes, BENCH gives HSM MB/s per chunk size, verify and install work on the board |
| O1 | I2S1 board test: tone under HSM load, with CPU-only control and LCD DMA | O0 (same board), PCM5100A wired | S | Verdict per case: CLEAN or a named fault. Decides if audio may run during verify. |
| O2 | Asset-store sink: a `siv_fwu`-style sink that writes verified chunks into the asset store region (pack store or our own region), with the flash policy hook | O0 | M | Host test with fake flash: no write before verify, same call-order guarantees as the firmware sink |
| O3 | Wi-Fi to SIV path in the product image: HTTP POST body streamed in 4 KB chunks into the SIV engine, ACK per chunk, no PSRAM stage | O2, D0 | L | Update file of 1 MB arrives over Wi-Fi and is stored. Counters correct. UI runs. |
| O4 | HSM linked into the product image: resolve driver conflicts with the Wi-Fi crypto library, DMEM budget (about 50 KB: 33 KB workspace + chunk buffer), audit | O0, O1 | M | Product image builds, DMEM free stays at or above the 16 KB audit limit, KAT passes inside the product image |
| O5 | Integrate with flash-write experiment (D10): per-chunk stalls with video and melody running | O3, O4, D9 | M | Table E1-E8 filled with real OTA traffic, not only `FLASH STRESS` |

D11 in section 6 becomes "O2 to O5". Until O0 passes, the benchmark can only use `FLASH STRESS` and the existing PSRAM upload as stand-ins, and every OTA time in the report must say "estimated" or "stand-in".

### 9.5 Open decisions for the OTA part

1. **DECIDED (owner, 2026-11-25): the OTA payload is one image of code plus assets.** Dyson's maximum image is about 11 MB, far too large for code alone, so their image must contain the video assets. So the firmware path (A/B slot, trial, accept) stays in the demo, and the "assets only" idea is dropped. Consequences:
   - The SIV demo's firmware updater is closer to the target than I first thought. G1 (wrong payload) shrinks to: the image must carry assets, and the new firmware must find them after the switch.
   - **Scope of this demo (owner, 2026-11-25): the 11 MB image is a later stage on a 16 MB flash. This demo only has to show it is possible.** Dyson will use 16 MB flash in the product, so the 4 MB limit is a limit of our board, not of Dyson's design.
   - **Flash size on our board:** The Toolbox A/B map on this 4 MB board gives two vendor slots of 1.1 MB each, and the product Wi-Fi image alone is about 1.69 MB, so a real A/B update of a product-size image does not fit here. We do not try to make it fit.
   - **What we do:** (a) run the SIV A/B flow at what fits (the demo image of about 80 KB, plus a padded test payload up to the 1.1 MB slot size), measure time per MB at several sizes, and extrapolate to 11 MB; (b) measure the product-image UI, video and audio under the OTA's CPU, HSM and flash load. SIV3 (TI 16 MB board, about 6.7 MB per slot) is the next step if a 16 MB board is available; it is not a prerequisite for this demo.
   - **State this plainly in the report:** the 4 MB board is the limit here, the 16 MB flash is Dyson's plan, and the 11 MB number is an extrapolation with stated assumptions (linear HSM and flash cost, Wi-Fi rate held constant), not a measurement.
2. **Transport.** Wi-Fi is needed for the real use case. UART is fine for bring-up (O0) only.
3. **Key handling.** The demo uses the public RFC test key. For Dyson, state clearly that the benchmark uses a test key, and that key provisioning is out of scope.
4. **In place vs staging.** Per-chunk verify-then-write makes in-place natural. The asset pack is replaced while the old one may be playing, so playback of the old pack must stop or the pack must be double-buffered. Still open (spec 8.1 item 1).
5. **Extrapolation.** With a store of 1.31 MB we measure about 0.3, 0.7 and 1.3 MB, then extrapolate to 11-12 MB. HSM and flash scale linearly, but erase time per sector and Wi-Fi rate do not necessarily stay constant over long transfers. State the extrapolation limits.

## 10. Open questions

1. Fan: exact Delta model, supply voltage, PWM frequency, tach pulses per revolution, and how it is wired (MOSFET or direct)?
2. Backlight: can we wire the panel's Lite pin to a free 3.3 V pad for dimming, or should WATCH just use panel sleep?
3. Watch time: set by console command only, or also SNTP over Wi-Fi?
4. Is Wi-Fi joined during WATCH (so an OTA can start any time), or does WATCH turn the radio off? This decides the power number.
5. Which 15 s idle timeout, and should video end by itself or loop until clicked?
6. Modes: is speed stepping enough on the fan screen, or do we also want a mode (auto/sleep) control?
7. Power measurement: which instrument do we have for current per state?
8. Do we have real Dyson animation assets, or do we generate our own for everything?

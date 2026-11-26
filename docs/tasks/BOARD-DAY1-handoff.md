# Board day 1: handoff for the agent working on the board

Written 2026-11-25 for the session on 2026-11-26. Board #2X (LP-EM-CC35X1ET), XDS110 serial `LS4205DO`, console `COM17` 115200 8N1. **Nothing below has ever run on this board with the code from this branch.** Every number in `docs/` for the demo (watch, buttons, clips, SIV OTA, I2S under HSM) is host-only or a doc estimate until you measure it.

Read first: `AGENTS.md`, `docs/build-here.md`, `C:/Users/a0513644/OneDrive - TEXAS INSTRUMENTS/Desktop/dyson/architecture-plan.md` (sections 5, 6.0 and 9) and `benchmark-spec.md` (outside the repo, read-only).

## 0. Rules for this session

- Only the owner is at the board. You prepare commands, run what the owner allows, and write down exact results. If a step needs a physical action (press, wire, replug), say so and wait.
- **Flashing the SIV demo (section 3) erases the product's asset pack and saved Wi-Fi settings** (different flash map). Save anything wanted first (`ASSET LIST`; a pack held only in PSRAM is lost on reflash or power cycle). Restore the product image afterwards (section 6).
- No fuse command except the read-only `get_fuse_data`, no HUK, SPS or protected storage. Stop and report on any fuse difference, as the SIV2 handoff says.
- Record every result in `docs/board-day1-results.md` (create it) with the command, the raw output lines, and pass or fail. Label estimates as estimates. Do not edit `docs/ROADMAP.md`.
- Builds take about 25 minutes (`docs/build-here.md`). Start the product build first and do the other steps while it runs.

## 1. State of the tree at handoff

- Host: `scripts/check-mingw.ps1 -Config Release` passed 35/35 on 2026-11-25 (before the last firmware glue; rerun it).
- Firmware: the Wi-Fi image built, signed and passed `fw_audit.py` on 2026-11-25 (signed image 1,731,052 B, app slot headroom 75,284 B, DMEM free 41,203 B, DTCM free 11,878 B). A rebuild with later edits was running at handoff: check `build/fw-rebuild.txt` (last line `exit=0`?) and the warning count. If it is missing or failed, rebuild: `scripts/build-fw.ps1 -MakeVariables "TICLANG_ARMCOMPILER=C:/ti/ti-cgt-armllvm_release GMAKE=C:/ti/ccs2110/ccs/utils/bin/gmake.exe"` with `C:\python3` and the ffmpeg bin directory on PATH (see `docs/build-here.md`).
- **Demo glue (landed 2026-11-25, compiled and linked: `build/fw-rebuild2.txt` ends `exit=0`, 0 warnings in our files and in the SDK, `fw_audit.py` passed; signed image 1,735,772 B, app slot headroom 70,564 B (floor 65,536 B, so about 5 KB of margin left), DMEM free 41,203 B, DTCM free 11,750 B; the image in `build/fw` is this one unless something rebuilt it since):**
  - The product firmware still **boots the old fan scene**. The demo is an extra scene: send `LV SCENE app`.
  - `platform/cc35xx/demo_app.{c,h}` creates `ui_app` (watch / fan / video screens) and owns the hooks. `lvport.c` calls `demo_app_step()` each frame in scene 3 and routes typed button events from `input_lvgl.c` to `ui_app_event()`.
  - The hooks are **placeholders that only count**: video start/stop, melody on/off, fan speed, power profile. The real drivers are tasks D7 (video), D5 (melody), D4 (fan PWM and tach), D6 (low power). Video never actually plays and the fan is not driven yet.
  - Console: `LV SCENE app`, then `APP` prints `APP state=watch|fan|video melody=0|1 time=HH:MM:SS speed=<pct> video_start=.. video_stop=.. melody_on=.. melody_off=.. fan_speed=.. power_active=.. power_watch=..`. `LV STATS` appends the same line and names the scene `app`.
  - Time of day starts at 00:00:00 (no RTC source yet); the watch hands run from the LVGL tick. Setting it needs a console command that nothing implements yet.
  - Not verified on a board: that the app scene draws correctly on the ST7789, the 1 Hz redraw behaviour, the slide cost, and the idle-timeout power behaviour. Host numbers (watch about 13 µs per 16 ms tick) are not board numbers.

## 2. Priorities (do them in this order)

| # | Step | Why it matters | Time |
|---|---|---|---|
| 0 | Flash the product image (the glue is in it, section 1), boot, run `LV SCENE app`, then `APP`. With the owner at the board: click BTN-1 or BTN-2 (watch to fan, `power_active` +1), tap BTN-1 in the fan screen (speed steps 33/66/100/0, `fan_speed` +1), tap BTN-2 (state `video`, `video_start` +1, placeholder screen), tap again (back to fan), hold BTN-2 over 600 ms (`melody_on` +1), wait 15 s in the fan screen (back to `watch`, `power_watch` +1). Compare with the simulator: `spi_sim.exe --scene app --script "..."` | Everything in the UI track needs it | 30 min |
| 1 | **D0 baseline** on the product image: reproduce spi_screen's numbers (section 4) | Every later number is compared with it | 30 min |
| 2 | **O0**: SIV demo bring-up (section 3) | OTA numbers are all estimates until this passes | 60-90 min |
| 3 | **O1**: I2S under HSM load (section 5) | Decides whether audio can play while an OTA verifies (scenario T2) | 25 min |
| 4 | Buttons: physical NAV and FUNC presses (section 4, last table) | Pins GPIO2 and GPIO36 and the 600 ms long press were never tried | 15 min |
| 5 | Restore the product image and the asset pack (section 6) | Leave the board usable | 15 min |

If time is short, do 1, 2, 3 in that order and report what is left.

## 3. O0: standalone SIV OTA demo bring-up

Follow `docs/tasks/SIV2-board-handoff.md` section by section (it has the exact commands, expected output, the fuse read before and after `SIV ACCEPT`, rollback tests, negative cases and interruption tests). Notes for this PC:

- Use `scripts/build-siv.ps1`, `scripts/flash-siv.ps1`. These were written for the other PC and have **not** been run on this one. The SIV build uses the same TI Clang and SysConfig; if it fails on paths with spaces, apply the same relative-path idea used for the product makefile (see `docs/build-here.md`) in `firmware/siv_demo/makefile`, and say what you changed.
- The Toolbox runtime is `.\build\fw\toolbox-runtime\simplelink-wifi-toolbox.exe` in the SIV2 handoff; after the product build above it exists.
- Python needs `cryptography` (AESSIV) and `pyserial`: check with `py -3 -c "import cryptography, serial"`. If missing, tell the owner (`pip install` through the corporate proxy is theirs to decide); do not install without asking.
- **Minimum useful result if time is short:** `SIV KAT` pass, `SIV BENCH` (HSM vs software MB/s per chunk size), one `SIV UPDATE VERIFY` and one `SIV UPDATE INSTALL` of the 1.1.0.0 image with the `SIV DATA update` line (uart, crypto, flash ms, slowest chunk, start/erase ms). Then the trial, reject and rollback. The fuse-comparing `SIV ACCEPT` step is last; **stop on any fuse difference**.
- **What to extract for the benchmark (architecture-plan section 9):**
  1. HSM throughput per chunk size (4, 8, 16 KB) from `SIV BENCH`.
  2. Time per chunk: UART, crypto, flash (`SIV DATA update`), slowest chunk, erase time at `start`.
  3. Longest masked-interrupt interval seen during an erase (the doc says up to about 47 ms; we need our own number).
  4. Whether a verify or install blocks the console or other tasks (the demo has none; note any hang).
  5. Seconds per MB at UART 115200, and the extrapolated time for 1, 6.7 and 11 MB (label as extrapolation).

## 4. D0: product image baseline and button check

Build and flash the product image (`scripts/build-fw.ps1`, `scripts/flash.ps1 -Serial LS4205DO`; dry run first with `-DryRun`). Then on COM17 (`python -B tools/console.py COM17 <seconds> "<cmd>" ...`), compare with `docs/hardware-profile.md`:

| Check | Command | Reference (spi_screen docs, not ours) |
|---|---|---|
| Boot banner and build ID | boot | `SPI SCREEN build=<hash>` |
| Fan UI sweep, CPU and fps | `LV SCENE fan`, `LV DEMO sweep`, `SYS RESET`, `SYS LOG 1000` for 10 s | idle about 33%, 56.7 fps |
| Fan UI realistic | `LV DEMO realistic` | idle about 69%, 52 fps |
| Video, graphics-like | `ASSET PLAY v_motion` | 30 fps, late 0 |
| Memory | `SYS MEM` | DMEM free about 36-41 KB, DTCM about 12-14 KB |
| Tone | `AUDIO TONE 1000 1000`, then `AUDIO STATUS` | underruns 0 (needs the PCM5100A wired, see `docs/audio.md`) |
| Wi-Fi | `WIFI JOIN <ssid> <password>` (owner provides), `WIFI STATUS` | joined |

Buttons (the owner presses; do this with the typed-event build, `CC35_INPUT_BTN_EVENTS=1`, the default):

| Action | Expected |
|---|---|
| `INPUT` | old fields, then `btn_events=1 btn_queued=0 btn_accepted=0 btn_consumed=0 btn_dropped=0` |
| Tap BTN-1 | `btn_accepted` +1 |
| Hold BTN-2 over 600 ms | one event while held, none on release (`btn_accepted` +1) |
| `INPUT NAV SHORT`, `INPUT FUNC LONG` | counters +1 each |

If a counter does not move on a physical press, check the pin and pull configuration (`firmware/cc35xx/spi_screen.syscfg`: BP.19 = GPIO2, BP.40 = GPIO36) and say so; do not guess a fix on the board.

Also record, for the demo plan: the actual boot-to-first-frame time, and the demo `APP` commands' results if section 2 step 0 landed (watch to fan on a click, 15 s idle return, video hook counters).

## 5. O1: I2S under HSM load

Follow `docs/tasks/I2S1-board-handoff.md`. It needs the opt-in image (`-MakeVariables CC35_HSM_I2S_TEST=1`, a separate 25-minute build) and **Wi-Fi off**. The suite is about 12 minutes (`python -B tools/hsmi2s.py --port COM17 --seconds 60 --out build/i2s1-board.log`). The DAC is optional (the counters work without it). Report the per-case verdict (`CLEAN`, `HSM_ONLY_FAULT`, `LOAD_FAULT`, `HSM_FAULT`) in a table. What each means for us:

- All `CLEAN`: audio may run during a SIV verify. T2 can run as planned.
- `HSM_ONLY_FAULT`: audio must pause or be separated from verify. Tell the owner; this changes scenario T2 (see architecture-plan risk R13).
- `LOAD_FAULT` or unmatched controls: inconclusive. Rerun the CPU control; report.

## 6. Restore

1. Rebuild and flash the default product image (`scripts/build-fw.ps1`, `scripts/flash.ps1 -Serial LS4205DO`).
2. Re-upload the asset pack if it was lost: `python -B tools/packload.py COM17 <pack>` or Wi-Fi `tools/packpush.py`; `ASSET SAVE` for the persistent store (1,310,656 B max). Our demo packs are under `build/demo/` (`demo_1p3mb.bin` etc., see `docs/demo-assets.md`).
3. `ASSET LIST`, `ASSET PLAY fan_intro` (after loading the demo pack).

## 7. What to report back

A short table, one row per step: done / partly / not done, the key numbers, and anything that contradicts the docs or the plan. Specifically answer:

1. Does the product image build, flash and boot with the typed buttons and (if present) the app scene? CPU and memory vs the reference.
2. SIV OTA: HSM MB/s, time per chunk, erase time, longest stall, seconds per MB.
3. Does audio survive HSM load (O1 verdicts)?
4. Do the physical buttons behave (short, long at 600 ms, no event on release after long)?
5. New risks or doc errors found.

Open questions for the owner that block later work (architecture-plan section 10): the Delta fan model and wiring, backlight pin wiring, whether Wi-Fi stays on in the watch screen, and the power-measurement instrument.

# Task FS1: Live fan screen (real RPM, screen drives the fan PWM)

**Starting point:** latest commit. Read first: `AGENTS.md`, `ui/ui_fan.{c,h}`, `ui/ui_demo.{c,h}`, `ui/ui_ctrl.{c,h}`, `ui/ui_app.{c,h}`, `platform/cc35xx/lvport.c`, `platform/cc35xx/demo_app.c`, `platform/cc35xx/fan.{c,h}`, `platform/cc35xx/fan_console.c`, `platform/cc35xx/input_lvgl.c`, `sim/sim_main.c`, `tests/test-sim.ps1`, `tests/test-app.ps1`, `tools/fw_audit.py`, `docs/hardware.md` (fan section).

## Why

The owner demos the board on 2026-11-29 and 2026-12-01. The boot screen is the bench fan scene (`LV SCENE fan`) running `LV DEMO sweep`: an 8 s scripted triangle of speed, temperature, heat and mode. None of it comes from the fan, and turning the encoder (`LV DEMO off`) changes the number on screen but never the PWM. In the `app` scene the RPM label exists but nothing calls `ui_app_set_rpm()`. The fan driver already measures RPM well: `fan_status()` uses the median-span tach (Delta EFC0812DB, about 4,900 RPM at 100%).

## Deliverables

1. **A `live` profile for the fan scene** (`LV DEMO live`, simulator `--demo live`), the product boot default.
   - The big number shows the **measured RPM**. The small caption names it ("RPM"), and the commanded PWM % appears as secondary text near it.
   - The speed control (encoder, buttons, console `INPUT`) sets the commanded %. A change sets the PWM at once through a platform hook. It never busy-waits and never calls the fan driver from `ui/`.
   - The PWM can also change from outside (console `FAN <pct>`, the benchmark tools, the coming PC GUI). The screen then follows the driver's duty within one refresh. There's no feedback loop: the UI writes the duty only on a user change, never because it just read a new value.
   - The fan icon spins in proportion to the measured RPM (full scale = 4,900 RPM at the current icon speed for 100%), smoothed so a single tach update doesn't jerk it.
   - There's no temperature sensor. In `live`, show the temperature as `--.- C` rather than a fake value. Heat and mode stay as user-settable UI state with no hardware effect, and nothing animates them on its own.
   - RPM 0 / tach timeout: show `0`. No stale value after the fan stops.
2. **Platform feed** (`platform/cc35xx/`): the LVGL task reads `fan_status()` at about 4 Hz (it takes a short critical section, so no faster). It pushes RPM and duty into the UI through a small `ui/` setter API you add. The same feed calls `ui_app_set_rpm()` in the `app` scene, and the `app` scene's `fan_set_speed` hook keeps working.
3. **Benchmarks unchanged:** `LV BENCH` still runs its sweep/realistic profiles and restores the profile afterwards; `live` isn't one of the benchmark profiles. `LV DEMO off|sweep|realistic` behave as before. The console help line lists `live`.
4. **Simulator:** `--demo live` uses a simulated fan, a first-order lag towards `pct × 49` RPM with about 1.5 s time constant, through the same `ui/` setter. Add a simulator test (screenshot/state dump like the existing ones) showing the RPM label follows a commanded speed. Existing simulator tests keep passing; refresh a reference image only if it's the boot-default one and you say so.
5. **Lite image unaffected** (`CC35_OTA_LITE=1` has its own status screen). It must still build and pass its audit.
6. **Docs:** `docs/hardware.md` fan section (one paragraph: the live screen, the 4 Hz feed and who owns the duty), and `docs/firmware.md` if it lists `LV DEMO` profiles.

## Flash headroom (hard constraint)

The default product has only about **256 B** of signed headroom above the 65,536 B floor (VP1b: signed 1,740,544 B, `app_slot_headroom` 65,792). Estimate the signed size from the unsigned link plus 6,848 B, and show the arithmetic. Keep the change small: reuse existing labels and fonts and add no new font or image. If it doesn't fit, report the shortfall and candidate savings with their sizes and stop. Don't remove features or move memory regions to make it fit. The `CC35_SIV_OTA=1` benchmark image is an accepted under-floor exception.

## Boundaries

You run in the main repo; nobody else edits these files while you work. **No git writes** (no commit, stash, reset, branch or checkout). No hardware, COM ports, flashing or network. Never open `secrets/`. `third_party/`, `C:/Users/ido42/Documents/Repos/doom_cc35/` and `C:/ti` are read-only. `ui/` includes only `lvgl.h`, `ui/` headers and the C standard library. AGENTS.md rule 9 (antivirus): edit with the edit tool, run builds only through `scripts/*.ps1 -File`, and never copy or rename an executable and run the copy. Don't edit `docs/ROADMAP.md` or the plan files at the repo root.

## Acceptance criteria

- [ ] `powershell -ExecutionPolicy Bypass -File scripts/check.ps1` passes, including the new simulator test
- [ ] `powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1` (default product) links with 0 project warnings and passes `fw_audit.py`; signed-headroom arithmetic shown
- [ ] `scripts/build-fw.ps1 -MakeVariables "CC35_OTA_LITE=1 CC35_SIV_OTA=1"` (lite B) links with 0 project warnings
- [ ] `scripts/build-fw.ps1 -MakeVariables "CC35_SIV_OTA=1"` links with 0 project warnings (audit exception expected)

## Final message format

1. Files changed
2. Design: the `ui/` setter API, who owns the duty, how the feedback loop is avoided, icon smoothing
3. Numbers: flash before and after for each build, estimated signed headroom
4. Commands run with results
5. Board steps for the reviewer: exact console commands and what the screen should show (for example `FAN 50` → about 2,450 RPM within about 3 s)
6. Risks, not verified

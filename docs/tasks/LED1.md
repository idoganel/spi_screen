# Task LED1: the LED strip gets its own task, ready for demo effects

**Starting point:** latest commit (`LED0`, the six-LED SPI0 bench, board-tested 2026-12-18). Read first: `AGENTS.md`, `docs/led-poc.md` (board results and "Proposed video fix"), `platform/cc35xx/led_poc.c`/`.h`, `tests/fw/test_led_poc.c`, `firmware/cc35xx/app/main_app.c` (console loop), `platform/cc35xx/bringup.h` (task priorities), `platform/cc35xx/spi0_guard.c`, `platform/cc35xx/lvport.c` (`lvport_start`/`lvport_execute`: the request/reply queue pattern to copy), `firmware/cc35xx/makefile` (`CC35_LED_POC`, `CC35_DEMO`, `CC35_XFLASH`).

**Boundaries:** no git writes, no COM ports, no flashing, no network, never open `secrets/`. `third_party/` and `C:/ti/` are read-only. No change to the LCD, audio, video or OTA paths in this task.

## Goal

The strip froze for the whole video because the console task schedules it and stays inside `ASSET PLAY` for the clip. Move the LEDs into their own FreeRTOS task, so they keep animating during video, audio, installs and long console commands. Make it part of the 16 MB demo image. Prepare the inputs and the effect selection for three effects that follow as separate tasks (LED2 update progress, LED3 fan heat, LED4 video ambient light), so each of those only fills in one effect file and one producer hook.

## Deliverables

1. **Rename** the module from a bench to a feature: `platform/cc35xx/led_strip.c`/`.h` (prefix `led_strip_`), build flag `CC35_LED` (replaces `CC35_LED_POC`, same constraints: `CC35_XFLASH=0`, `CC35_OTA_LITE=0`, `CC35_LCD_DMA_SDK=0`, error otherwise). Rename the test to `tests/fw/test_led_strip.c`.
2. **LED task** (static allocation):
   - The sole owner of the SPI0 handle, the wire buffer and all animation state. Keep the existing waveform, DMA transfer, SPI0 guard and error handling unchanged.
   - Priority just below the media tasks: `CC35_PRIO_MEDIA - 1`, at least 1 (add `CC35_PRIO_LED` to `bringup.h` with a comment saying why).
   - While running: a 33 ms period with `vTaskDelayUntil` semantics, but never a burst of catch-up frames after a late wakeup (skip missed periods). While off: block on its request queue, no periodic wakeups.
   - Console commands become requests through a queue with a reply, as `lvport` does. A command that cannot get a reply within a bounded time answers `LED ERROR busy` instead of hanging the console.
3. **Inputs for the effects** (`led_strip.h`), callable from any task, never blocking, cheap enough for per-frame paths (no printf, no locks held across work):
   - `led_strip_ota(phase, permille)`: phase is one of idle, verifying, erasing, writing, passed, failed (an enum you define), progress 0–1000.
   - `led_strip_fan(duty_pct)`.
   - `led_strip_ambient(rgb)`: the latest colour from the video, with its time of arrival so a stale colour expires.
   - Nothing calls these yet, except your tests. LED2–LED4 add the callers.
4. **Effect selection and effect files.** A pure, host-testable function chooses the effect each frame and renders six RGB values from the inputs and the time:
   - Order: update activity (any non-idle OTA phase, and passed/failed for a few seconds after) > video ambient (while a fresh ambient colour exists) > fan (default).
   - One file per effect, each a pure function with the same signature: `platform/cc35xx/led_fx_ota.c`, `led_fx_fan.c`, `led_fx_ambient.c`. In this task each one renders the existing cyan chase as a placeholder (ambient may show its colour if trivial). Keep them free of FreeRTOS and TI headers so the host tests compile them.
   - A global brightness cap applied after rendering, default about 25%, settable with `LED BRIGHT <0-100>` (protects the 5 V supply and eyes).
5. **Console commands:** `LED AUTO` (effect selection, the default at boot in a `CC35_LED=1` build), `LED RUN` (force the chase), `LED TEST`, `LED OFF`, `LED BRIGHT <n>`, `LED STATUS`. `LED STATUS` adds `mode=`, the selected effect, and `max_gap_us=`, the longest time between consecutive frames since the last `LED RUN`/`LED AUTO`, measured on the RTC microsecond clock (`sys_stats_now_us`). Keep `max_transfer_us`.
6. **Demo image:** the 16 MB demo preset (`CC35_DEMO=1 CC35_FLASH_MB=16`) defaults to `CC35_LED=1` and `CC35_XFLASH=0` (the demo panel does not use the external flash stream). Explicit `CC35_XFLASH=1` with `CC35_LED=1` still fails the build. Other builds default to `CC35_LED=0`.
7. **Docs:** update `docs/led-poc.md` (or rename to `docs/led.md` and fix links) with the task design, commands and the board retest below; `docs/pinout.md` if needed; `docs/memory-map.md` before/after for the demo preset (`scripts/memmap.ps1`); the `LED1` row in `docs/ROADMAP.md` (status and result only; do not add rows).

## Tests

Host (`tests/fw`): effect selection order and expiry (OTA result hold time, stale ambient), brightness cap, the frame scheduler (a late wakeup skips periods instead of bursting), and the existing waveform/DMA tests under the new names.

## Acceptance

- [ ] `scripts/check.ps1` passes; 0 warnings in our files.
- [ ] `scripts/build-fw.ps1 -MakeVariables "CC35_DEMO=1 CC35_FLASH_MB=16 VERSION=0.6.0.2"` builds (signing may be unavailable in the sandbox; say so).
- [ ] The default build (no variables) still builds and does not contain the LED driver.

## Board retest (for the reviewer)

Load `build/demo-real-av.bin` into PSRAM. With the strip running in `LED AUTO`, record `LED STATUS`, run `ASSET PLAY v_real 2`, start a verify-only transfer (`python -B tools/siv_push.py <ip> <siv> --verify --rate 250`) about 0.5 s into the play, then read `LED STATUS` again. Expect about 300 LED frames over 10 s, `max_gap_us` under about 70,000, continuous visible motion, all 300 video frames presented with 0 late, 0 dropped, 0 audio underruns and 0 SPI errors. Repeat with `LED OFF` to compare CPU idle.

## Final message

1. Files changed. 2. Task design: priority, period, ownership, how commands reach the task. 3. Memory before/after for the demo preset. 4. Test and build results, and what was not run. 5. Exact board steps and expected output. 6. Risks or things noticed but not changed.

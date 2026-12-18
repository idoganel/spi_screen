# Task LED2: Update progress on the LEDs

**Starting point:** latest commit (`LED1` merged: the LED task, inputs and effect selection). Read first: `AGENTS.md`, `docs/led-poc.md` ("LED task"), `platform/cc35xx/led_strip.h`, `led_fx.h`, `led_fx.c`, `tests/fw/test_led_strip.c`.

**Boundaries:** no git writes, no COM ports, no flashing, no network, never open `secrets/`. `third_party/` and `C:/ti/` are read-only. This task runs in parallel with two other LED effect tasks, so change only the files named below. Do not edit `led_strip.c`, `led_fx.c`, the other effect files or `tests/fw/test_led_strip.c`.

**Shared rules for every effect:** six LEDs sit in a row above the screen, behind a white diffuser, so neighbouring LEDs blur together: prefer whole-strip colour, brightness and smooth motion over single-pixel detail. The effect function is pure (no FreeRTOS, TI or OS headers), renders at full scale and leaves the brightness cap to `led_fx_render`. It runs every 33 ms. Use `now_ms` for animation; the 1 ms tick runs slow during a flash erase, which is accepted.

## Goal

During a firmware update the strip shows what the board is doing, so the audience can follow it from across the room. The security story should be visible: a tampered file is rejected with a clear red signal.

## Deliverables

1. **Producer hook** in `platform/cc35xx/ota/ota_verify.c` (guarded by `#if CC35_LED`): call `led_strip_ota(phase, permille)` at each phase change and as progress advances (at most a few times a second, never per byte): verifying (verify-only transfers), erasing (install slot preparation and `POST /ota/erase`), writing (install), passed (verify passed or image staged), failed (any rejection, including a tampered chunk), and idle where the state returns to idle. Progress is received bytes over total, 0–1000; erasing has no progress. Keep the hook out of per-chunk hot loops beyond a cheap integer compare.
2. **Effect** in `platform/cc35xx/led_fx_ota.c` (replace the placeholder):
   - Verifying: blue fills from the first LED in proportion to progress, with a soft bright head moving along the filled part.
   - Erasing: amber breathing, about 1 Hz.
   - Writing: green fill in proportion to progress, same style as verify.
   - Passed: the whole strip green, one gentle pulse, held for the 3 s result window.
   - Failed: the whole strip red, flashing three times, then steady red for the rest of the 3 s window.
   - Fill uses partial brightness on the boundary LED, so progress moves smoothly instead of in sixths.

## Tests and docs

- Host tests in a new file `tests/fw/test_led_fx_ota.c`, registered in `tests/fw/CMakeLists.txt` next to `test_led_strip` (`/W4 /WX`). Test the colours and timing at the key inputs, and every edge case named above.
- Add one section `## Update progress` at the end of `docs/led-poc.md`: what it shows, the inputs, and what to look for on the board.
- In `docs/ROADMAP.md` change only the status cell of the `LED2` row.

## Acceptance

- [ ] `scripts/check.ps1` passes; 0 warnings in our files.
- [ ] `scripts/build-fw.ps1 -Unsigned -MakeVariables "CC35_DEMO=1 CC35_FLASH_MB=16 VERSION=0.6.0.2"` builds (signing is not possible in the sandbox).

## Final message

1. Files changed. 2. The effect: colours, timing and the input mapping, in a short table. 3. Cost per frame, from reasoning or a host measurement. 4. Test and build results, and what was not run. 5. Exact board steps and what to see. 6. Risks or things noticed but not changed.

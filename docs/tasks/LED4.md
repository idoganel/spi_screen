# Task LED4: Ambient light from the video on the LEDs

**Starting point:** latest commit (`LED1` merged: the LED task, inputs and effect selection). Read first: `AGENTS.md`, `docs/led-poc.md` ("LED task"), `platform/cc35xx/led_strip.h`, `led_fx.h`, `led_fx.c`, `tests/fw/test_led_strip.c`.

**Boundaries:** no git writes, no COM ports, no flashing, no network, never open `secrets/`. `third_party/` and `C:/ti/` are read-only. This task runs in parallel with two other LED effect tasks, so change only the files named below. Do not edit `led_strip.c`, `led_fx.c`, the other effect files or `tests/fw/test_led_strip.c`.

**Shared rules for every effect:** six LEDs sit in a row above the screen, behind a white diffuser, so neighbouring LEDs blur together: prefer whole-strip colour, brightness and smooth motion over single-pixel detail. The effect function is pure (no FreeRTOS, TI or OS headers), renders at full scale and leaves the brightness cap to `led_fx_render`. It runs every 33 ms. Use `now_ms` for animation; the 1 ms tick runs slow during a flash erase, which is accepted.

## Goal

While a full-screen video plays, the six LEDs above the screen take the colours of the top of the picture, so the picture seems to continue above the display.

## Deliverables

1. **Ambient input with six colours.** Change `led_strip_ambient()` to take six colours, one per LED, left to right, and store them in the inputs. You may edit `led_strip.h` (that function only), the ambient fields of `led_fx_inputs_t` in `led_fx.h`, and the ambient setter in `led_strip.c`. Change nothing else in those files.
2. **Sampling in the platform players**, not in `assets/` (shared with the simulator): in the band send callbacks of `platform/cc35xx/av_player.c` (with audio) and `platform/cc35xx/asset_player.c` (silent), guarded by `#if CC35_LED`. When band 0 (the top 34 rows) of a frame is sent, average it into six 40-pixel-wide columns.
   - Sample sparsely (for example every 4th pixel of every 4th row) so the cost stays well under 50 µs per frame at 160 MHz. Measure or estimate it and report it.
   - The pixels are RGB565 in wire byte order in the default mode; handle the native mode too, or say why it cannot occur during video.
   - A frame whose top band is skipped (unchanged) must still refresh the timestamp with the last colours, so the effect does not expire during a static top.
   - Never block, print or take a lock in this path.
3. **Effect** in `platform/cc35xx/led_fx_ambient.c`: show the six colours with a light saturation boost and smoothing over about 100 ms so cuts don't flicker. Very dark colours stay dark (no colour noise from black areas).
4. Report in the final message what happens to the ambient colours when a play ends (the effect expires after 250 ms and the fan effect returns).

## Tests and docs

- Host tests in a new file `tests/fw/test_led_fx_ambient.c`, registered in `tests/fw/CMakeLists.txt` next to `test_led_strip` (`/W4 /WX`). Test the colours and timing at the key inputs, and every edge case named above.
- Add one section `## Video ambient light` at the end of `docs/led-poc.md`: what it shows, the inputs, and what to look for on the board.
- In `docs/ROADMAP.md` change only the status cell of the `LED4` row.

## Acceptance

- [ ] `scripts/check.ps1` passes; 0 warnings in our files.
- [ ] `scripts/build-fw.ps1 -Unsigned -MakeVariables "CC35_DEMO=1 CC35_FLASH_MB=16 VERSION=0.6.0.2"` builds (signing is not possible in the sandbox).

## Final message

1. Files changed. 2. The effect: colours, timing and the input mapping, in a short table. 3. Cost per frame, from reasoning or a host measurement. 4. Test and build results, and what was not run. 5. Exact board steps and what to see. 6. Risks or things noticed but not changed.

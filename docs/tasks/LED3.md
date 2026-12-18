# Task LED3: Fan speed shown as heat on the LEDs

**Starting point:** latest commit (`LED1` merged: the LED task, inputs and effect selection). Read first: `AGENTS.md`, `docs/led-poc.md` ("LED task"), `platform/cc35xx/led_strip.h`, `led_fx.h`, `led_fx.c`, `tests/fw/test_led_strip.c`.

**Boundaries:** no git writes, no COM ports, no flashing, no network, never open `secrets/`. `third_party/` and `C:/ti/` are read-only. This task runs in parallel with two other LED effect tasks, so change only the files named below. Do not edit `led_strip.c`, `led_fx.c`, the other effect files or `tests/fw/test_led_strip.c`.

**Shared rules for every effect:** six LEDs sit in a row above the screen, behind a white diffuser, so neighbouring LEDs blur together: prefer whole-strip colour, brightness and smooth motion over single-pixel detail. The effect function is pure (no FreeRTOS, TI or OS headers), renders at full scale and leaves the brightness cap to `led_fx_render`. It runs every 33 ms. Use `now_ms` for animation; the 1 ms tick runs slow during a flash erase, which is accepted.

## Goal

The idle demo shows the fan screen most of the time. The strip follows the fan, so it looks like part of a dryer: cool and calm at low speed, warm and lively at high speed.

## Deliverables

1. **Producer hook** in `platform/cc35xx/fan.c` (guarded by `#if CC35_LED`): call `led_strip_fan(duty_pct)` wherever the duty changes (`fan_set_duty`) and once after `fan_init`. Read `fan.c` first for the context it runs in; the setter must stay safe there.
2. **Effect** in `platform/cc35xx/led_fx_fan.c` (replace the placeholder):
   - Duty 0 (fan off): slow cyan breathing, about one breath every 4 s (the case design uses a cyan glow).
   - Duty 1–100: colour moves from cool cyan at low duty through white to warm orange at full duty; a soft wave travels along the strip, faster with duty (about 0.3 to 2 passes per second).
   - Changes of duty must not jump: ease colour and speed towards the new duty over about half a second (keep the eased state inside the effect, derived from `now_ms`, or in a small static, and say which).

## Tests and docs

- Host tests in a new file `tests/fw/test_led_fx_fan.c`, registered in `tests/fw/CMakeLists.txt` next to `test_led_strip` (`/W4 /WX`). Test the colours and timing at the key inputs, and every edge case named above.
- Add one section `## Fan heat` at the end of `docs/led-poc.md`: what it shows, the inputs, and what to look for on the board.
- In `docs/ROADMAP.md` change only the status cell of the `LED3` row.

## Acceptance

- [ ] `scripts/check.ps1` passes; 0 warnings in our files.
- [ ] `scripts/build-fw.ps1 -Unsigned -MakeVariables "CC35_DEMO=1 CC35_FLASH_MB=16 VERSION=0.6.0.2"` builds (signing is not possible in the sandbox).

## Final message

1. Files changed. 2. The effect: colours, timing and the input mapping, in a short table. 3. Cost per frame, from reasoning or a host measurement. 4. Test and build results, and what was not run. 5. Exact board steps and what to see. 6. Risks or things noticed but not changed.

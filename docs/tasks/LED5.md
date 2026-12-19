# Task LED5: 16-LED ring around the screen

**Starting point:** latest commit (LED1-LED4 merged and tested on the board with six LEDs in a row). Read first: `AGENTS.md`, `docs/led-poc.md` (sections "LED task", "Update progress", "Fan heat", "Video ambient light" and "LED2-LED4 board result"), `platform/cc35xx/led_strip.h`, `led_strip.c`, `led_fx.h`, `led_fx.c`, `led_fx_fan.c`, `led_fx_ota.c`, `led_fx_ambient.c`, the ambient code at the top of `platform/cc35xx/asset_player.c` and its use in `av_player.c`, and the `tests/fw/test_led_*.c` files.

**Boundaries:** no git writes, no COM ports, no flashing, no network, never open `secrets/`. `third_party/` and `C:/ti/` are read-only. Do not change the LED task's timing, priority, stack, queue, SPI settings, pin or the `spi0_guard` use. Do not change `assets/` (shared with the simulator).

## Goal

The six-LED strip above the screen is replaced by a ring of 16 WS2812B LEDs around the square screen (same data pin, same level shifter, one chain). Make every LED effect use the ring well. The ring sits behind a diffuser, so neighbouring LEDs blur together: prefer smooth motion around the ring over single-pixel detail.

## Deliverables

1. **Count.** One constant, `LED_STRIP_COUNT 16u`. Nothing else may assume 6 (wire buffer, test pattern, chase, `led_strip_ambient()` and its single-colour broadcast, the asserts, the tests). One update is then 2 x 256 padding + 16 x 24 = 896 bytes on the wire; check it stays under the SDK DMA job limit and report the transfer time at 6.67 MHz.
2. **Ring geometry.** Effects work in ring positions: position 0 at 12 o'clock, increasing clockwise as seen from the front. Map ring position to the LED's index in the chain in one place, using two settings, because the physical first LED and its direction are not known yet:
   - make variables `CC35_LED_RING_TOP` (chain index of the LED at 12 o'clock, default 0) and `CC35_LED_RING_CW` (1 if chain index increases clockwise from the front, default 1), passed as `-D` defines, in the existing `CC35_LED` block of the makefile;
   - a console command `LED RING <top 0-15> <CW|CCW>` that changes them at run time (not stored), and shows them in `LED STATUS`;
   - `LED TEST` must make the mapping easy to see: ring position 0 red, position 1 green, position 4 (3 o'clock) blue, the rest dim white. Describe in `LED` help and in the docs how to read the two settings off the ring with it.
3. **Effects on the ring:**
   - **Chase** (`LED RUN`): one soft dot going round clockwise, about one turn every 2 s.
   - **Fan heat** (`led_fx_fan.c`): keep the colours (cyan breathing when off, cyan to white to orange with duty) and the 500 ms easing. Replace the left-to-right wave with a pattern that turns round the ring like the fan: speed rising with duty, from about 0.3 turn/s at low duty to about 2 turns/s at 100%. Keep it soft (for example two or three bright lobes with smooth falloff).
   - **Update progress** (`led_fx_ota.c`): verify (blue) and install write (green) fill the ring clockwise from 12 o'clock in proportion to progress, like a progress circle, with a soft fractional edge on the leading LED and a gentle highlight travelling round the filled part. Erasing (amber breathing), passed (green pulse) and failed (three red flashes, then red) use the whole ring.
   - **Video ambient** (`led_fx_ambient.c` keeps the boost, black threshold and 100 ms fade): each LED takes the colour of the edge of the picture nearest to it, so the picture seems to spill out around the screen. Use the ray from the screen centre at the LED's angle to find the edge point; average a small patch just inside that edge (for example about 30 px along the edge by 20 px deep, sampled sparsely). Corners and edge midpoints each get an LED.
4. **Sampling in the platform players** (still only in the shared send callback of `asset_player.c`, used by both players, guarded by `#if CC35_LED`). Frames arrive as 7 bands of 34 rows plus a 2-row band 7. The left and right edges come from every band, the top from band 0 and the bottom from band 6 (and 7 if you use it).
   - Precompute the sample points (a `static const` table, or computed once), not trigonometry per frame.
   - A band that is skipped (unchanged) keeps that band's last contribution, so a static edge does not go dark. The av player still publishes once per frame as now, even when no band was sent.
   - Total sampling cost under 100 µs per frame at 160 MHz; estimate or measure it and report it. Never block, print or take a lock in this path. Handle both wire and native pixel order, as now.
   - Keep the `ASSET_PLAYER_AMBIENT_TEST` arrangement working so the sampling stays host-testable.
5. **Power.** Keep the 25% default brightness cap. Report the worst-case 5 V current of 16 LEDs at the cap (full white) and at `LED BRIGHT 100`, with the per-LED figure you assumed.

## Tests and docs

- Update the existing host tests for 16 LEDs and add tests for: the ring mapping (top and direction, both settings, wrap-around), the chase position, the fan pattern turning at the right speed and direction, the OTA fill (0, partial with fractional edge, 1000 permille), and the ambient sampling (a frame with distinct colours on top, right, bottom and left edges and in the four corners lands on the right ring positions; a skipped band keeps its last colours). `/W4 /WX`.
- `docs/led-poc.md`: change the top and the "Wire with power off" and effect sections from six LEDs in a row to the 16-LED ring; add a short "Ring mapping" section with the `LED TEST` / `LED RING` procedure. Keep the dated board-result sections as they are (they describe the six-LED strip) and say so in one line above them.
- `docs/ROADMAP.md`: change only the status cell of the `LED5` row.

## Acceptance

- [ ] `scripts/check.ps1` passes; 0 warnings in our files.
- [ ] `scripts/build-fw.ps1 -Unsigned -MakeVariables "CC35_DEMO=1 CC35_FLASH_MB=16 VERSION=0.6.0.6"` builds if the sandbox can read the asset pack; otherwise say so and build what you can.

## Final message

1. Files changed. 2. Each effect on the ring in a short table (colours, motion, timing). 3. Wire size and transfer time, sampling cost per frame, power figures. 4. Test and build results, and what was not run. 5. Exact board steps: how to find `CC35_LED_RING_TOP` and `CC35_LED_RING_CW` with `LED TEST` and `LED RING`, then what to see for each effect. 6. Risks or things noticed but not changed.

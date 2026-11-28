# Task PS1: Fast playback stop, and a tach that ignores bus noise

**Starting point:** latest commit. Read first: `AGENTS.md`, `platform/cc35xx/fan.{c,h}`, `docs/hardware.md` (fan section), `docs/chip-limits.md` #12, `platform/cc35xx/asset_player.c`, `platform/cc35xx/av_player.c`, `platform/cc35xx/asset_service.c` (`asset_service_upload_pending`), `platform/cc35xx/web.c` (HTTP routes), `tools/packpush.py`, `docs/wifi.md`.

## Why (owner, board #2X, 2026-11-28, demo image)

1. **The fan reading jumps** between the true speed and about **twice** it, for example 3,037 and 6,065 RPM at 56% duty, while the CPU and LCD bus are busy: the LVGL demos at 96% CPU. On the live fan screen, with light LCD traffic, it's stable. The fan tops out at about 4,900 RPM, so 6,000 isn't real. A reading of 2× means an extra falling edge in most periods, and the median-span method (`fan_tach_compute`) can't reject glitches once more than half the intervals are split. Likely cause: the open-collector tach line with a pull-up rises slowly, and noise from the 40 MHz LCD SPI makes it cross the threshold twice on the rising edge, so the falling-edge ISR fires once mid-period.
2. **Stopping a video takes up to 30 s.** `ASSET PLAY` runs on the console task, so the console can't take a command until the play ends, and the PC panel's Stop waits for all loops.

## Deliverables

1. **Tach pulse-width filter:**
   - Trigger on both edges. Commit a falling-edge stamp only when the line has stayed low for at least `FAN_TACH_MIN_LOW_US`, 500 µs to start with: a real low half-period at 6,000 RPM with 2 pulses per revolution is about 2.5 ms.
   - A falling edge followed by a rising edge sooner than that is a glitch: count it, and drop it.
   - It holds no adaptive state, so it can't lock up the way the rejected 3/4-period gate did.
   - Keep the median-span computation as a second line of defence.
   - Keep `FAN STATUS glitches=`, now counting the rejected edges.
   - Add a host test for the filter and the compute logic if they can be split from the SDK calls (a fake stamp stream: clean; one glitch per period; random glitches; spin-up). Otherwise explain why not.
2. **Fast stop:**
   - Add `POST /asset/stop` to the existing HTTP server. It sets a stop request that both play paths (video-only in `asset_player.c` and A/V in `av_player.c`) check at every frame boundary, the same way they check `asset_service_upload_pending()`.
   - The play ends within one frame. Audio stops cleanly with no click (ramp or zero-fill the last block if needed). The play's result line reports `interrupted=1` and the reason `stop`.
   - The endpoint returns JSON `{"ok":true,"playing":0|1}`, where `playing` says whether a play was running.
   - The request is cleared when a new play starts.
   - Also add a UART path if one is cheap: for example, the UART receive callback sets the same request on a Ctrl-C byte (0x03), but only if the console driver already has such a hook. Don't restructure the console.
   - `tools/packpush.py` gains `stop(ip)` for the PC panel.
3. **Flash:** the default product must keep passing `fw_audit.py`; its headroom is small, so measure. If it doesn't fit, put the UART path behind the demo build and report the numbers. The demo preset must fit its slot. Lite B is unchanged (1,331,804 B).
4. **Docs:** the fan section in `docs/hardware.md` (the filter, plus the hardware hint: an RC filter at the MCU pin, roughly 1 kΩ series and 10 nF, and routing the tach wire away from the SPI), and `docs/wifi.md` (the stop route).

## Boundaries

No git writes, no hardware, COM ports, flashing or network. Never open `secrets/`. `third_party/`, doom_cc35 and `C:/ti` are read-only. AGENTS rule 9. Run one build at a time. Don't edit `docs/ROADMAP.md`, `tools/demo_gui/` or the plan files at the repo root.

## Acceptance criteria

- [ ] `scripts/check.ps1` passes, with the new host tests
- [ ] Signed builds with 0 project warnings: default product (audit passes), lite B (unchanged), and the demo preset `CC35_DEMO=1` built last

## Final message format

1. Files changed
2. Design: the filter and stop paths
3. Numbers: sizes and audits
4. Commands run with results
5. Board steps with expected output (fan: `LV SCENE stress` with `FAN 56`, then `FAN STATUS` every second; stop: `curl -X POST http://<ip>/asset/stop` during `ASSET PLAY v_real 6`)
6. Risks

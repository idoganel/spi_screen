# Task GUI2: Demo panel: Network card, fast Stop, product OTA install

**Starting point:** latest commit. Read first: `AGENTS.md`, `docs/tasks/GUI1.md`, `docs/demo-gui.md`, `tools/demo_gui/` (all), `tests/test_demo_gui*.py`, `tools/wifi.py`, `tools/packpush.py`, `tools/siv_push.py`, `docs/wifi.md`, `docs/tasks/PS1.md`, `docs/tasks/O1c.md`.

## Why (owner feedback on the panel, 2026-11-28)

- "Overall looks good." But it has no indication of the network, and it doesn't show the OTA ability the owner wants to demo tomorrow.
- Stop takes up to 30 s, because the board can't stop a play. PS1 adds `POST /asset/stop`.
- The fan chart jumped between the true RPM and 2× it under load. That's a measurement glitch that PS1 fixes in firmware, but the panel shouldn't amplify such outliers.

## Deliverables

1. **Network card:** a new card, or merged into the header if the layout is better that way. Keep the 1280x720 to 1920x1080 fit rules and the visual style of the current window.
   - **Fields:** network name (SSID; read the saved profile name from the credentials file, never show the password), IP, signal as bars plus dBm (RSSI), channel, link up-time.
   - **Live throughput:** the current upload rate during pack and update transfers (KB/s), and the total bytes this session.
   - **State pill:** Connected, Connecting… or Lost (from `WIFI LOST` notices).
   - **Source:** `WIFI STATUS` on the console, or the `wifi` block that `packpush` status returns (`rssi`, `channel`, `uptime_ms`, `rx_bytes`, `heap_free`); see `docs/wifi.md` and `tools/packpush.py`. Poll at most every 2 s when the console is free.
   - **Reconnect:** a button that rejoins the network with the saved credentials (`wifi.py` join), and a network chooser if the credentials file holds several profiles.
2. **Fast Stop:**
   - Stop calls `POST /asset/stop` (PS1's `packpush.stop(ip)`) and expects the play to end within about 1 s, then resumes LVGL.
   - If the route is missing (HTTP 404, older firmware), fall back to today's wait and say "Stopping after this loop…".
   - The plain *Video* button and both highlights all use it.
3. **OTA:** make the update card clearly show what the running image can do.
   - Read `BENCH INFO` `ota=verify|install` and `flash_mb=` (added by O1c). If missing, fall back to today's lite or product detection.
   - With `install`, show Install, then Reboot, Accept and Rollback on the product image too, using the existing lite workflow: reconnect across reboots, show the trial version and slot, accept or reject.
   - Show the running version and slot in the header pill and in the card ("Running 0.3.0.0 · slot A").
   - The update list shows each file's version. Read it from the SIV container header with `tools/siv_pack.py`'s parser; check that file for the right function.
   - The step strip shows Download → Authenticate → Write → Reboot → Trial → Accepted for install, and Download → Authenticate for verify-only.
4. **Fan chart robustness:** plot the median of the last 3 RPM samples, and show the raw value only in the Engineering panel, so a single bad sample can't spike the chart.
5. **Tests:**
   - Extend the replay fixture and tests: network card values, a `WIFI LOST` notice, Stop via the route and the 404 fallback, the product install flow with `ota=install`, and the fan median.
   - The offscreen layout tests must pass at all four sizes with the new card.
   - Render screenshots offscreen with `QT_QPA_FONTDIR` set to `C:/Windows/Fonts`, and look at them with the Read tool before finishing. The scratchpad script `C:/Users/ido42/AppData/Local/Temp/claude/aefa3804d3aabc4e/021cb8e9-b58e-4f89-ab8d-fe3fff0ecb79/scratchpad/polish_shot.py` shows how.

## Boundaries

Only `tools/demo_gui/`, `tests/test_demo_gui*.py`, `tests/fixtures/demo_gui/`, `docs/demo-gui.md`, and small backwards-compatible hooks in `tools/wifi.py`, `tools/packpush.py` and `tools/siv_push.py` (keep their CLIs and tests unchanged; PS1 adds `packpush.stop`, so if it isn't there yet, add the same function with the same signature: `stop(address, timeout=5) -> dict`). No firmware. No git writes, no hardware, COM ports or network. Never run the GUI without `QT_QPA_PLATFORM=offscreen` (the owner is using the desktop). Never open `secrets/`. AGENTS rule 9.

## Acceptance criteria

- [ ] `python -B tests/test_demo_gui.py` and the offscreen test pass; `scripts/check.ps1` passes
- [ ] Screenshots at 1280x720 and 1920x1080 for: idle, highlight running, product install in trial, network lost

## Final message format

Files changed, what changed visually, test results, absolute screenshot paths, risks.

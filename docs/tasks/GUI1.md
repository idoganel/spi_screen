# Task GUI1: Demo control panel on the PC (PySide6)

**Starting point:** latest commit. You run in a git worktree and you're the only agent editing it. Read first: `AGENTS.md`, `tools/benchrun.py` (`Board`, `fields`, `tool_command`), `tools/siv_push.py` (`push`, `control`, `checked_path`), `tools/wifi.py`, `tools/packpush.py`, `tools/console.py`, `docs/wifi.md`, `docs/siv-ota.md`, `docs/benchmark-experiments.md` (metric definitions), `platform/cc35xx/sys_stats.c` (`sys_line_format`, `SYS CPU`), `platform/cc35xx/fan_console.c`, `platform/cc35xx/lvport.c` (console help text), `docs/tasks/FS1.md`, `docs/tasks/DEMO1.md`.

## Who it's for

The owner shows this window to an audience on a shared laptop screen: a team leader on 2026-11-29, more people on 2026-12-01. The board's own display sits next to it. The window is part of the show, not a dev tool:

- Calm and readable on a shared screen: big live numbers in plain words ("Frames per second", "Dropped frames", "Audio", "CPU load", "Download speed"). No raw log on the main view.
- One click per demo moment. No typed commands, file paths or credentials on screen (the Wi-Fi password is never displayed or logged).
- Every headline number has a 60 s live chart behind it, so the audience sees *stability*: a flat 30 fps line while an update downloads.
- An "Engineering" panel, hidden by default: raw console, SYS CPU per task, `BENCH INFO`, last result JSON.
- No dev-only aids (no "look now" indicator).

## Look

- Title: **CC35xx demo**.
- Dark theme matching the board UI: background `#101b27`, panels slightly lighter, text `#e8f2f7`, dim `#56697a`, accent teal `#50dcca`, warning amber, error red. A system sans font.
- Target a 1920×1080 laptop at 125-150% scaling. Must stay usable at 1366×768 with no clipped text. F11 toggles full screen.

```
┌──────────────────────────────────────────────────────────────────────────────┐
│  CC35xx demo                         ● Board  ● Wi-Fi 10.100.102.28  v0.2 · slot B │
├──────────────────────────────────────────────────────────────────────────────┤
│  HIGHLIGHTS   [ ▶ Video + audio + update ]  [ ▶ Video + update ]  [ ■ Stop ] │
├────────────────────────┬────────────────────────┬────────────────────────────┤
│  DISPLAY               │  CHIP                  │  FAN                       │
│     30.0 fps           │     CPU load  41 %     │     2,450 RPM              │
│     0 dropped frames   │  ▁▂▂▃▂▂▂▂▃▂▂  (60 s)   │     target 50 %            │
│     Audio OK (0 gaps)  │  Video ▮▮▮ UI ▮ Wi-Fi ▮│  ▁▂▄▆▇▇▇▇▇ (60 s)          │
│  ▇▇▇▇▇▇▇▇▇▇ (60 s)     │  Update ▮   Idle ▮▮▮▮  │  [Off][Low][Med][High]     │
│  [Fan screen] [Video]  │                        │  ──────●──────── 50 %      │
│  [LVGL demo ▾]         │                        │                            │
├────────────────────────┴────────────────────────┴────────────────────────────┤
│  FIRMWARE UPDATE  (AES-SIV over Wi-Fi)                                       │
│  update 0.2 ▾   [ Verify ] [ Install ] [ Send tampered file ]                │
│  Download ─ Authenticate ─ Write ─ Reboot ─ Trial ─ Accepted                 │
│  ████████████████░░░░░░░░  62 %   248 KB/s   ETA 4 s                         │
├──────────────────────────────────────────────────────────────────────────────┤
│  status line                                                [ Engineering ⌄ ]│
└──────────────────────────────────────────────────────────────────────────────┘
```

Order by importance (owner, 2026-11-28): the **highlights** (video + update + audio first, then video + update), then display and update, with the fan as a bonus.

## Behaviour

1. **Connect:** open the COM port from settings, read `BENCH INFO`, join Wi-Fi through `wifi.py` logic with the saved credentials file if the board isn't up, and show the IP. Show the version and slot from `siv_push --status` when Wi-Fi is up.
2. **Highlights.** Each runs as one button and ends by itself:
   - *Video + audio + update:*
     - if `ASSET LIST` doesn't show the demo clip and its `_audio` entry, upload the configured pack with `packpush` (with progress);
     - start the board's `SYS LOG 500` stream, run `LV PAUSE` then `ASSET PLAY <clip> <loops>` (enough loops to outlast the update);
     - about 1 s after the first frame, start an update verify (`siv_push.push(... install=False, rate=<cap>)`) of the configured update file;
     - when the play ends, `LV RESUME`.
   - The panel shows live fps, dropped frames (gap > 50 ms), audio underruns, CPU and download speed, then a short summary card: "150 KB/s · 30.0 fps · 0 dropped · audio OK".
   - *Video + update:* the same with `ASSET PLAY <clip> <loops> noaudio` (DEMO1 adds `noaudio`; if the board rejects it, grey the button out and say why in the tooltip).
   - *Stop:* stops the update upload, waits for the play to finish (there's no stop command), and resumes LVGL.
3. **Display buttons:**
   - *Fan screen* sends `LV RESUME`, `LV SCENE fan` and `LV DEMO live` (FS1).
   - *Video* plays the clip once.
   - The *LVGL demo* list is filled from `BENCH INFO` field `lvgl_demos=` (DEMO1, a comma list such as `widgets,benchmark,stress,music`). If the field is missing or 0, hide the list. Selecting a demo sends `LV SCENE <name>`.
4. **Fan:**
   - Presets 0/33/66/100 and a slider send `FAN <pct>`. Debounce the slider: send on release, plus at most 4 Hz while dragging.
   - Poll `FAN STATUS` at 4 Hz when the console is free. The chart shows RPM with the commanded % as a dashed target line, scaled at 4,900 RPM per 100%.
5. **Update card:**
   - Lists the update files from settings: friendly names and a "tampered" flag. *Verify* is always available.
   - *Install* (then Reboot, Accept, and Rollback by rebooting without accept) shows only when the running image reports install support. Today that's the lite image (`variant=lite-siv` or as `BENCH INFO` reports it); check `firmware/cc35xx/app/main_app.c` and `docs/siv-ota.md` for the exact field.
   - The step strip lights up from the progress callback and the result JSON.
   - Reconnect the UART and Wi-Fi by itself across the reboot, and show "Rebooting… / Trial 0.2 / Accepted".
   - A tampered file ends in red: "Rejected: authentication failed", with the board's reason.
6. **Engineering panel:** a raw console with a command box, the last `SYS CPU` table, `BENCH INFO`, and the last result JSON. A "Copy" button for the log.

## Data sources

| Shown | Source |
|---|---|
| fps, dropped, audio underruns, CPU load | `SYS LOG 500` lines: deltas between consecutive lines of video frames, `over50`, `underruns`, idle ticks over time (`sys_line_format` fields); reset with `SYS RESET` at the start of a highlight |
| CPU by group | `SYS CPU` task lines, grouped in one table in the code (for example lvgl → UI, lcd_console/media → Video, transport/tcpip → Wi-Fi, siv/ota → Update, IDLE → Idle) |
| RPM, commanded % | `FAN STATUS` |
| Update progress, KB/s, result | `siv_push.push(progress=...)` and its result JSON |
| Version, slot | `siv_push.control(ip, 'status')` (see `siv_push.py` for the real call) |

The board's console blocks while `ASSET PLAY` runs, but the `SYS LOG` stream keeps coming from its own task. While a play runs, queue other commands and show the fan as "paused".

## Structure

- `tools/demo_gui/` package with `python -B tools/demo_gui.py [--settings PATH] [--replay LOG]`.
- PySide6 6.11 and its built-in QtCharts are already installed (Python 3.14). Add no other package. pyserial is available.
- **One board worker thread** owns the serial port: it serializes commands, splits stream lines from replies by prefix, and reconnects by itself. **One network worker** handles HTTP. The UI thread only draws, through Qt signals and slots.
- Import and reuse `benchrun.Board`, `benchrun.fields`, `siv_push.push` and `control`, and the `wifi.py` and `packpush.py` helpers. Copy no logic. If a helper needs a small refactor to be importable (for example a progress callback), make it backwards compatible and keep its CLI and tests unchanged.
- **Settings:** `build/demo_gui.json` (git-ignored), created with defaults on first run:
  - port `COM17`;
  - credentials `build/wifi-tira.json`;
  - pack `build/demo-real-av.bin`, clip `v_real`, loops 6;
  - update files `build/o1b2-2.siv` (named "update 0.2") and `build/o1b2-3-bad.siv` (named "tampered", tampered=true);
  - rate cap 250 KB/s.

  A settings dialog edits these. Paths go through `siv_push.checked_path`. Never open `secrets/`.
- **Replay mode:** `--replay LOG` feeds a recorded console transcript to the board worker, with a fake HTTP layer that plays back progress and a result. The whole UI, including the highlights, can then run with no board. Add a small sample transcript under `tests/fixtures/demo_gui/`, built from the documented line formats (not from a real capture).
- **Tests:** unit tests (no display needed) for:
  - line parsing and demultiplexing;
  - fps, drop and CPU delta computation from SYS lines;
  - CPU grouping, settings defaults and validation;
  - the highlight state machine driven by replay;
  - one offscreen smoke test (`QT_QPA_PLATFORM=offscreen`) that builds the main window at 1366×768 and 1920×1080 and checks no widget overflows its parent.

  Wire them into `scripts/check.ps1` the same way the other Python tests are.

## Boundaries

No git writes, no hardware, COM ports, flashing or network: test only with replay and offscreen. Never open `secrets/`. `third_party/`, doom_cc35 and `C:/ti` are read-only. Don't edit firmware, `ui/`, `sim/` or `docs/ROADMAP.md`. AGENTS rule 9 (antivirus): edit with the patch tool, no large inline PowerShell, never copy and run an executable.

## Acceptance criteria

- [ ] `powershell -ExecutionPolicy Bypass -File scripts/check.ps1` passes, including the new GUI tests (offscreen)
- [ ] `python -B tools/demo_gui.py --replay tests/fixtures/demo_gui/<sample>` runs both highlights end to end with no board attached
- [ ] Existing CLIs (`siv_push.py`, `benchrun.py`, `wifi.py`, `packpush.py`) and their tests are unchanged in behaviour
- [ ] `docs/demo-gui.md`: how to start the panel, the settings, what each button sends to the board, and a 5-minute demo run order

## Final message format

1. Files changed
2. Design: threads and signals, the parsing and delta maths, the highlight state machine, reconnect across reboot
3. Commands run with results
4. Board steps for the reviewer: exact first-run steps on COM17 and what each card should show
5. Risks, not verified

# Task GUI5: live dashboard from the board stream: CPU, threads, fan and the SPI display link, also during plays

**Starting point:** latest commit (after GUI4c). Read first: `AGENTS.md`, `docs/tasks/GUI4b.md`, `docs/demo-gui.md`, `docs/firmware.md` section "SYS TASKS" (with the 2026-12-03 board result), `tools/demo_gui/` (all of it, especially `workers.py` `set_log_period`, `poll`, `read_cpu`, `receive`, `show_task_load`; `protocol.py` `TaskStream`, `CPU_GROUPS`; `window.py` Display, Chip and Fan cards, `Metric`), `tests/test_demo_gui*.py`, `tools/telemetry_cost.py`, `platform/cc35xx/sys_stats.c` (`sys_stats_line`, `sys_spi_*`), `common/sys_metrics.c/.h`, `tests/test_sys_metrics.c`.

## Why

Today the CPU and fan cards come from console polls (`SYS CPU` at 1 Hz, `FAN STATUS` at 4 Hz). `ASSET PLAY` blocks the console, so both cards freeze for every play, which is the moment the audience watches. The Fan card even says "paused". The customer also asked for "CPU loading per thread" and "data throughput". The dashboard shows only CPU groups and the Wi-Fi upload, and the display link, which the owner wants shown most, isn't on screen at all.

GUI4b put per-task CPU and fan on the board's stream. Board #2X measured it on 2026-12-03:
- the line costs about 0.3 percentage points of CPU at 4 Hz;
- it suspends the scheduler for 36 µs per snapshot;
- frames, drops and audio were unchanged.

The 1 Hz `SYS CPU` poll it replaces takes the stack-scanning snapshot, 1.1–1.7 ms of scheduler suspension each time.

### Owner decisions (2026-12-03)

- The per-task line stays **on whenever the panel is connected**: `SYS LOG 500 tasks`, and `SYS LOG 250 tasks` while recording. The console polls for CPU and fan stop. Confirm the board does less work with the bench modes in deliverable 5.
- The SPI display link gets a proper place on the dashboard (the owner's priority in this task).
- 16 MB images only. Firmware may change.

## Deliverables

### 1. Firmware: exact SPI counters on the stream

`spi_pct` and `spi_bps` on `SYS t=` are averages since the last `SYS RESET`, so the panel cannot get a per-interval value from them precisely. Append two raw counters to `SYS t=` (`sys_line_t`, `sys_line_format`, `tests/test_sys_metrics.c`):

- `spi_bytes=<n>`: the low 32 bits of `sys_spi_bytes`, the display bytes sent since `SYS RESET`.
- `spi_busy=<n>`: the low 32 bits of the SPI busy time in run-time ticks (8 µs), including a transfer still running at the sample, as `sys_stats_line` already computes for `spi_pct`.

The PC takes deltas modulo 2^32 between rows with no reset in between. A `t` that goes backwards is a reset; skip that interval, as `Telemetry` does today. Keep the existing fields unchanged. Check `perfrun.parse_line`, `benchrun` and the panel parsers with the longer line, and that the line still fits `sys_text` (1,024 B) with room to spare. Report its length.

### 2. Panel: the stream feeds CPU, threads and fan at all times

- On connect, `set_log_period` sends `SYS LOG 500 tasks` (`SYS LOG 250 tasks` while recording).
  - An image that rejects `tasks` falls back to today's behaviour: plain `SYS LOG 500`, `SYS CPU` at 1 Hz, `FAN STATUS` at 4 Hz.
  - The worker decides once per connection and logs which mode it uses (one line in the console pane).
- With the task line live:
  - no `SYS CPU` and no `FAN STATUS` polling;
  - the CPU card (total, chart, group bars) and the Fan card (RPM, chart, target, slider position) update from every stream row, also during plays;
  - remove the "· paused" text on the Fan card for this mode;
  - the median RPM filter stays.
- The Engineering **SYS CPU** tab shows the per-thread table from the stream (name, %, sorted). Add a **Read SYS CPU** button there for the board's own cumulative report on demand. The console is busy during a play, so the button is disabled then.
- The **Fan raw** tab keeps working from stream values: raw, shown, duty.
- `FAN <duty>` commands from the slider and buttons stay as they are.

### 3. Panel: threads view in the Chip card

- Add a **Groups | Threads** switch in the Chip card. Groups is today's six bars.
- Threads shows the busiest threads as bars: at most 8, then one **Other threads** row. `IDLE` is not a thread here; show it as the card's free share.
- **Stable order:** rank by a slow average (about 5 s). The order changes at most every 5 s, and a bar's value updates every row. The audience must be able to read it, so rows must not jump around.
- **Friendly names** in one dictionary in `protocol.py`, next to `CPU_GROUPS`, with the board name in the tooltip:
  - `lcd_console` → "Display + video"
  - `lvgl` → "UI (LVGL)"
  - `audio` → "Audio"
  - `tcpip_thread` / `tcpip_threa` → "TCP/IP"
  - `http`, `http_accept` → "HTTP"
  - `cme` → "Wi-Fi manager"
  - `transport` → "Wi-Fi transport"
  - `eventThread` → "Wi-Fi events"
  - `wifi` → "Wi-Fi"
  - `sys_log` → "Telemetry"
  - `input` → "Input"
  - `Tmr_Svc` → "Timers"

  Unknown names show as they come.
- It must fit at 1366×768 and 1920×1080 like the rest; the existing offscreen fit tests cover both sizes.

### 4. Panel: SPI display link

- In the Display card, a **Display link** element next to Dropped frames and Audio (or a row under the fps chart, whichever fits both sizes better). It shows:
  - the link throughput per interval in MB/s (`spi_bytes` delta / interval, decimal MB);
  - **of the maximum**: `spi_hz` from `BENCH INFO` / 8, for example `of 5.0 MB/s` at 40 MHz;
  - the busy share: `spi_busy` delta / interval, as %;
  - SPI errors in red, only when the `spi_errors` count went up in this play or session.
- Add a small chart for the link rate, as the other metrics have, if it fits without crowding. If it doesn't fit, put the throughput number in the Display card header and say why in your report.
- CSV (`recorder.py`): add per-interval `spi_kb_s` and `spi_busy_pct` next to the existing `spi_*_since_reset` columns. Document both in `docs/demo-gui.md`.
- Images without the new counters: hide the element and leave the CSV cells empty.

### 5. Bench: confirm the board does less work

Add two modes to `tools/telemetry_cost.py`, interleaved with the others:
- `panel_poll`: `SYS LOG 500`, plus `SYS CPU` every 1 s and `FAN STATUS` every 0.25 s. This is today's panel; idle only, because the console is blocked in a play.
- `panel_stream`: `SYS LOG 500 tasks`, idle and play.

Report the same columns. The reviewer runs it on the board. Expected: `panel_stream` idle CPU below `panel_poll`, and no change in frames, drops or underruns in play.

### 6. Replay and tests

- The replay board:
  - accepts `SYS LOG 500 tasks`;
  - sends `spi_bytes`/`spi_busy` on `SYS t=`, with a believable rate during plays (for example about 1.4 MB/s at 30 fps of 240×240×2 B frames, near 0 when idle);
  - keeps the stream going during a play, as now.
- Tests:
  - the stream mode is chosen at connect, and an image rejecting `tasks` falls back to polling;
  - no `SYS CPU`/`FAN STATUS` commands are sent while the stream is live;
  - the CPU and Fan cards change during a play;
  - threads order is stable over 5 s and shows at most 8 rows plus Other;
  - SPI MB/s and busy % are right, including a 32-bit wrap and a reset;
  - the new CSV columns;
  - the dashboard still fits at both sizes.
- Host C test for the new `SYS t=` fields.

### 7. Docs

`docs/demo-gui.md`:
- the CPU, Fan and Display cards and their sources (stream vs polling fallback);
- the threads view and friendly-name list;
- the Display link element;
- the new CSV columns.

`docs/firmware.md`: the two new `SYS t=` fields.

## Boundaries

AGENTS.md rules: one task, no git writes, no hardware, COM ports, flashing or network. Never open `secrets/` or Wi-Fi credential files. `third_party/`, doom_cc35 and `C:/ti` are read-only. Don't edit `docs/ROADMAP.md`, other task files or `.theia/`. Firmware builds are unsigned, 16 MB demo preset, version below 0.6.0.0: `scripts/build-fw.ps1 -Unsigned -MakeVariables 'CC35_FLASH_MB=16 CC35_DEMO=1 VERSION=0.5.0.2'`.

## Acceptance criteria

- [ ] `scripts/check.ps1` passes. List every **skipped** test; your sandbox has no PySide6, so name the GUI suites that did not run.
- [ ] `py -3.14 -m unittest test_demo_gui test_demo_gui_recorder` from `tests/` passes 3 times in a row.
- [ ] The 16 MB demo build above has 0 warnings in our files. Report flash/RAM against the starting commit with `tools/memmap.py`.
- [ ] `tools/telemetry_cost.py --replay ...` runs every mode, including the two new ones.

## Board steps for the reviewer

1. Flash `0.5.0.2` with `-Serial LS420DOM`, load the `v_real` pack, and run `telemetry_cost.py --port COM25 --runs 3 --clip v_real --loops 6`. Compare `panel_stream` with `panel_poll`.
2. Panel: play a highlight. CPU, threads, fan and Display link all move during the play; threads order holds still. Display link shows about 1–2 MB/s during video, near 0 idle, `of 5.0 MB/s`.
3. Record the highlight. Check `spi_kb_s` and `spi_busy_pct` against `spi_bps_since_reset` over the whole play.

## Final message format

1. Files changed
2. Firmware: the new fields, line length, flash/RAM cost
3. Screens: what the Chip, Fan and Display cards show in each mode (stream, polling fallback)
4. Commands run, with results and skipped tests
5. Board steps and what to expect
6. Risks

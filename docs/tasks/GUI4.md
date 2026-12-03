# Task GUI4: Demo panel: Record button and CSV session log

**Starting point:** latest commit. Read first: `AGENTS.md`, `docs/demo-gui.md`, `docs/tasks/GUI1.md`, `docs/tasks/GUI2.md`, `tools/demo_gui/` (all of it, especially `protocol.py` `Telemetry`, `CpuWindow`, `wifi_status`, and `workers.py` `BoardWorker.receive`, `poll`, `read_cpu`, `play`), `tests/test_demo_gui*.py`, `platform/cc35xx/sys_stats.c` (`sys_line_format`, `SYS CPU`, the `SYS LOG` period limit).

## Why (customer request, 2026-12)

The customer asked for: "Exported .csv or .xlsx with raw data from everything on dashboard (FPS, OTA state, data throughput, fan speed, CPU loading per thread, …)". They want to analyse the data afterwards, so the log is the product, not a convenience.

Owner decisions (2026-12-02):

- CSV is the format. Excel opens it directly. No `.xlsx` unless the customer insists later.
- A **Record** button starts and stops the log. Recording works while the board is idle too, so idle periods are in the file.
- The sample rate is **4 Hz** (`SYS LOG 250`, the firmware minimum). The console runs at 4 Mbaud, so one log line costs about 1 ms of UART time.
- Interval values, not running totals. A long idle stretch must not dilute drops or underruns.
- Logs go to a `logs/` folder next to the settings file. The path is configurable.
- The board's UART text log is **not** saved.

## Status (2026-12-03)

Implemented and tested against the replay board (56 GUI tests pass). **Not yet run on the real board.** Deviations from the text below, all deliberate:

- **No per-task CPU during a play.** `ASSET PLAY` blocks the console, so `SYS CPU`, `FAN STATUS` and `WIFI STATUS` cannot be read for the length of a play. Those cells are empty for play rows (a held pre-play value would be wrong). The first `SYS CPU` after the play is the board's average over the whole play; `cpu_window_ms` says how long. True 4 Hz per-task CPU during playback needs firmware work (per-task load on the `SYS t=` line).
- **Log folder default** is `build/logs` (`build/` is already git-ignored), setting `log_dir`.
- **Extra columns:** `cpu_window_ms`, `xfer_last_kb_s` (the last finished transfer's KB/s).
- **First row** is a snapshot with `record_start` and the full context, written when Record is pressed.
- **Record needs the product image** (the one that answers `SYS CPU`), not Wi-Fi. A UART-only board records with empty Wi-Fi columns.
- Code: `tools/demo_gui/recorder.py` (file writing), `session.py` (panel events to rows), `workers.py` (sampling, 4 Hz period), `window.py` (button), tests in `tests/test_demo_gui_recorder.py`.
- `scripts/check.ps1` has no Python step, so it does not cover this task. Run `py -3.10 -m unittest tests.test_demo_gui tests.test_demo_gui_offscreen tests.test_demo_gui_recorder`.

## Open (do not block on it)

**Lost packets.** The owner asks the customer on 2026-12-03 what they mean (Wi-Fi/TCP during an update, the SPI display link, or audio buffers). Nothing the panel reads counts packets today. If it needs a new firmware counter, that is a separate firmware task, not part of GUI4. Keep the column layout open to appended columns: add a `columns` list in one place, so adding a stat is one line plus its source.

## Deliverables

### 1. Sampling

- **Master clock:** the board's `SYS t=` stream row, now at 250 ms. While recording the panel sends `SYS LOG 250`; when recording stops it goes back to the 500 ms the panel uses today. Keep both numbers as named constants in `workers.py`.
- One CSV row per stream sample. Fields that arrive on another path are filled with the latest reading:
  - `SYS CPU` per task: polled at 4 Hz while recording (1 Hz otherwise, as now).
  - Fan (`FAN STATUS`): already 4 Hz.
  - Wi-Fi status (RSSI, channel, link uptime): 0.5 Hz poll, held.
  - Transfer progress and OTA state: event driven, held.
- Every slow field has a companion `<name>_age_ms` column: how old the held reading is at the row's time. The analyst can tell a fresh reading from a repeated one.
- Do not take a sample from the UI thread. Recording state lives in the board worker. The UI only toggles it and shows status.
- Writing is append-and-flush per row (or every second at most), so a crash or a pulled cable loses at most a moment. A write error stops the recording, says so in the status line, and never stops the panel.

### 2. Columns

All values are per interval unless the name says `total`.

| Group | Columns |
|---|---|
| Time | `wall_time` (ISO 8601, local, ms), `t_s` (seconds since Record), `board_t_ms` (the `SYS t=` value), `interval_ms` |
| Context | `playing` (0/1), `play_kind` (`video`, `highlight`, `highlight_noaudio`, empty), `source` (`psram`/`flash`), `event` (see section 3) |
| Display | `fps` (video fps while playing, otherwise frame fps), `frames`, `video_frames`, `dropped` (over50 delta), `underruns` (delta), `audio_running` (0/1) |
| Board counters | `dropped_total_board`, `underruns_total_board` (the board's raw cumulative values, for cross-checks) |
| CPU | `cpu_total_pct`, one column per group (`cpu_ui_pct`, `cpu_video_pct`, `cpu_wifi_pct`, `cpu_update_pct`, `cpu_idle_pct`, `cpu_other_pct`), one column per board task (`cpu_task_<name>_pct`, lower case, name from `SYS CPU task=`), `cpu_age_ms` |
| Fan | `fan_rpm_raw`, `fan_rpm` (median filtered, as shown), `fan_duty_pct`, `fan_age_ms` |
| Wi-Fi | `wifi_state`, `wifi_ssid`, `wifi_rssi_dbm`, `wifi_channel`, `wifi_link_uptime_ms`, `wifi_age_ms` |
| Transfer / OTA | `xfer_kind` (`pack`/`verify`/`install`/empty), `xfer_sent_bytes`, `xfer_total_bytes`, `xfer_kb_s` (the meter's rate), `session_bytes`, `ota_mode`, `ota_running_slot`, `ota_trial` (0/1), `fw_version`, `ota_state` (`idle`, `downloading`, `authenticating`, `writing`, `rebooting`, `trial`, `accepted`, `failed`, `cancelled`) |

Rules:

- A missing value is an **empty cell**, never `0` or `-` (zero is a real reading for drops and underruns). Excel and pandas both read empty as missing.
- Numbers use `.` as the decimal separator and no thousands separator, whatever the Windows locale is. Quote nothing numeric.
- Task columns: the set of tasks is read from the first complete `SYS CPU` reading and fixed for the file. A task that appears later is a logged event (`new_task:<name>`), not a new column. A task that is absent in one reading is an empty cell.
- When the board resets its counters (`SYS RESET` at a highlight start, or a reboot), `Telemetry` and `CpuWindow` skip that one interval. The row is still written with `dropped`/`underruns`/CPU cells empty and `event=counters_reset`. Never write a negative delta.
- No secrets: SSID is allowed (the Network card already shows it); passwords and credentials-file paths are never written.

### 3. Events

Rows are not only samples. A state change writes into the `event` column of the next sample row, so the analyst can filter or plot vertical markers. If several events fall between two samples they are joined with `|`.

Events: `record_start`, `record_stop`, `play_start`, `play_end`, `play_stopped`, `update_start`, `update_result:ok`, `update_result:<reason>`, `reboot`, `wifi_lost`, `wifi_up`, `board_disconnected`, `board_connected`, `counters_reset`, `new_task:<name>`.

If the board disconnects mid-recording, the file stays open: write one row with `event=board_disconnected` and keep the recording armed, then continue (with `board_connected`) after the panel reconnects. Never silently stop.

### 4. File layout and header

- File name: `session_<YYYY-MM-DD_HHMMSS>.csv` in the log folder. New file per Record press. Never overwrite; if the name exists add `_2`.
- Encoding **UTF-8 with BOM** (`utf-8-sig`) so Excel shows non-ASCII correctly. Line ending `\r\n`.
- First lines are metadata, each starting with `# ` and a `key=value` pair, followed by the column header row. Keep them to a fixed list so a reader can skip lines starting with `#`:
  `# panel=CC35xx demo`, `# started=<ISO time>`, `# firmware=<version>`, `# bench_info=<BENCH INFO line>`, `# clip=<name>`, `# update_file=<name only, no path>`, `# rate_cap_kb_s=<n>`, `# sample_rate_hz=4`, `# baud=<n>`.
  Document in `docs/demo-gui.md`, with a pandas line (`pd.read_csv(path, comment='#')`) and the Excel note that Excel shows the `#` lines as ordinary rows.
- Also write `<same name>.json` beside it? **No.** One file only; the `#` header carries the metadata.

### 5. UI

- A **Record** button in the top bar (next to the board and Wi-Fi indicators): grey dot when idle, red dot and elapsed time `mm:ss` while recording, and the row count in its tooltip. Not in the Engineering panel: the customer will use it.
- A short, visible status line after stopping: `Saved 1,204 rows to logs/session_….csv`, with a button or link **Open folder**.
- Settings: `log_dir` (default `logs` relative to the settings file, as for other paths via `file_path`).
- Recording is allowed with no board connected? **No.** The button is disabled until the board is connected, with a tooltip saying why. A later disconnect is handled as in section 3.
- The panel keeps working at the same frame rate while recording. Measure it (below).

### 6. Replay and tests

- Add the recorder behind a small class (for example `tools/demo_gui/recorder.py`: `Recorder.start(meta)`, `.sample(row)`, `.event(name)`, `.stop()`) with no Qt import, so tests do not need a display.
- Unit tests (`tests/test_demo_gui*.py` style):
  - the column list and a full row against a fixed fake `SYS t=` + `SYS CPU` + `FAN` + `WIFI` transcript;
  - empty cell (not zero) for missing values; no negative deltas after a counter reset; a late-appearing task becomes an event and not a column;
  - age columns grow for held values and reset for fresh ones;
  - an idle stretch writes zero deltas, and a clip played afterwards does not change those rows (the "running total skew" case);
  - events join with `|`; `board_disconnected` keeps the file open;
  - header lines, BOM, `\r\n`, decimal point under a comma-decimal locale, unique file names, and a write error (read-only folder) stopping the recording without raising into the worker;
  - the recorder stops cleanly when `Recorder.stop()` is called twice.
- Extend the replay board (`tools/demo_gui/replay.py`) only as needed to drive a full highlight with recording on; the offscreen test records one highlight and checks the file.

## Boundaries

No git writes, no hardware, COM ports, flashing or network. Never open `secrets/`. PC tools only: no firmware change (the 250 ms period is already accepted by `SYS LOG`). `third_party/`, doom_cc35 and `C:/ti` are read-only. AGENTS rule 9. Add the file's use to `docs/demo-gui.md`; don't edit `docs/ROADMAP.md` or the plan files at the repo root.

## Acceptance criteria

- [ ] `scripts/check.ps1` passes
- [ ] A recording opens in Excel and `pandas.read_csv(path, comment='#')` with the documented columns, with no errors and no locale problems
- [ ] While recording, `SYS LOG 250` is active and the stream rows land at about 4 per second (median `interval_ms` within 250 ± 20 in the replay test)
- [ ] An idle recording followed by a 30 s highlight shows `dropped`/`underruns` at 0 in the idle rows and the real per-interval counts in the play rows
- [ ] Recording on/off does not change the panel's frame rate

## Board steps for the owner

1. Start the panel, connect, press Record, wait 10 s idle, play a highlight, stop. Open the CSV in Excel. Check: ~4 rows/s, per-task CPU columns filled, `age_ms` columns behave, `event` shows the play start/end and the update result.
2. Run the same highlight with Record off and on, and compare fps and `over50` on the Display card. They must match within noise.
3. Pull the USB cable mid-recording: the file must contain `board_disconnected`, and the log must continue after reconnect.

## Final message format

1. Files changed
2. Column list as written (so it can be sent to the customer)
3. Commands run with results
4. What to test on the board and what to expect
5. Risks, and anything found that needs a separate task (lost-packets counter, if the customer confirms it)

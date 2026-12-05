# Task GUI7: Record saves an Excel workbook and an HTML report instead of a CSV

**Starting point:** latest commit. Read first: `AGENTS.md`, `docs/demo-gui.md` (all of it, especially "CSV session log (Record)"), `tools/demo_gui/` (all of it), `tests/test_demo_gui*.py`, `tools/bench_trace.py`, `docs/tasks/GAP1.md` (firmware task running in parallel; it defines the new stream fields and trace events this task reads), and the section "Install while a video plays" in `docs/benchmark-experiments.md` (its results table is the kind of summary the owner wants generated automatically).

Reference data from the board (read-only, git-ignored, in the main repo, not in your worktree): `C:/Users/ido42/Documents/Repos/spi_screen/build/bench/install-av-2026-12-04/`. `install_av.py` there has `phases()`, the per-phase analysis that produced the table; `full1/` (erase during the video) and `pre1/` (pre-erased slot) each hold `console.log` (host-timestamped console), `trace.csv` (decoded board trace) and `summary.json`. Use trimmed copies as test fixtures under `tests/fixtures/demo_gui/`; replace the board IP with `192.0.2.10`.

## Why

Owner, 2026-12-05: the CSV "doesn't look comfortable for any analysis"; drop it, write an Excel workbook with separate sheets and charts, and an HTML report. Problems with today's file (`build/logs/session_2026-12-03_231916.csv` is a real example):

- one 90-column table mixing per-interval values, since-reset values (a "p99 since reset" column changes meaning row by row), static facts repeated on every row, panel state and 15 per-task columns with clipped names;
- mixed units in names (`p95_ms_…` next to `p50_us_…`), events squeezed into rows (`counters_reset|play_start`), `#` metadata lines that trip Excel and pandas;
- the results that matter are missing: the play result line (frames, late, gap statistics) and the update result (erase time, longest write, stalls) are reduced to `update_result:ok`;
- 4 Hz cannot show a single long frame, there is no per-frame data, and nothing marks when the erase or the write happened.

## Deliverables

1. **Session folder.** Record creates `<log_dir>/session_<date>_<time>/` (never overwritten, as today). While recording, the panel appends everything it receives to `journal.jsonl` there (one JSON object per line, flushed per line, so a crash loses at most the last line): stream samples, held readings, events with their details, the full play result line parsed to key/values, the full update result JSON, the session facts, and decoded trace records. **Stop** builds `session.xlsx` and `report.html` from the journal in a worker thread (the UI stays responsive) and the status line says where they are. The CSV writer, its columns and its tests go away.
2. **Rebuild without the panel:** `py -3.14 -m tools.demo_gui.report <session folder>` rebuilds both files from `journal.jsonl` (for a crashed panel, a workbook open in Excel during Stop, or a later format change). If the workbook can't be written (missing `xlsxwriter`, file locked), the HTML is still written, the journal is kept, and the status line gives the rebuild command.
3. **Per-frame data from the board trace.** While recording, and when `BENCH INFO` reports `trace=1`, every play (Video, both highlights) adds `TRACE RESET` and `TRACE ON` before `ASSET PLAY`, and `TRACE OFF` and `TRACE DUMP` after the play result. Decode the dump with `tools/bench_trace.py` (import it; don't copy the decoder). Without `trace=1`, or when not recording, the play sequence is exactly today's. Align trace time (RTC µs) to session time with the host time of the `ASSET PLAY` command and the first `frame_done` record; say in the docs that the alignment is about ±0.25 s. Don't change the play, install or verify flows otherwise (the owner decides the install-during-video flow on 2026-12-06).
4. **Phases.** For every play, split it the way `install_av.py` `phases()` does: `before_transfer`, `erase`, `write` (or `transfer` for verify-only), `after_transfer`; a play without a transfer is one `play` phase. Prefer the trace's `erase_start`/`erase_end` events (GAP1) and fall back to today's heuristic (longest gap in `http_read` records when the result's `ms_start` > 1000 ms). Frame gaps come from the trace timestamps.
5. **`session.xlsx`** (with `xlsxwriter`; not installed in your sandbox Python, see Tests). Sheets in this order, each with a frozen header row, units in every column name, numbers stored as numbers (not text), column widths that fit the header, and an autofilter:
   - **Summary:** one row per play and one per update. Play: start time, kind, clip, source, duration, frames, fps, frame-gap p50/p99/worst (ms), still-picture seconds (sum of gaps over 100 ms), gaps over 50 ms and over 100 ms, late, dropped, audio underruns, average CPU. Update: start time, verify or install, file name, size, result, total time, erase time, longest write, stalls, data KB/s, board CPU during the transfer. Use the board's numbers where the board reports them and say in a header comment which ones are computed by the panel.
   - **Phases:** one row per (play, phase): start and end (s from the play start), duration, fps, gap p50/p99/worst, still-picture seconds, late, underruns, receive KB/s, CPU.
   - **Charts:** native Excel charts referencing the data sheets: (a) fps and worst frame gap per interval over session time; (b) frame gap per frame for each play (scatter, ms); (c) CPU by group, stacked; (d) board receive rate (KB/s). Phases must be visible on the time charts (for example a phase series on a secondary axis); say what you chose.
   - **Timeline:** one row per stream interval, values for that interval only. About 20 columns: `time_s`, `clock`, `phase`, `fps`, `frames`, `frame_gap_max_ms` (from `vgap_max_us`; empty on firmware without it), `gaps_over50`, `late`, `dropped`, `underruns`, `audio_on`, `cpu_total_pct`, one `cpu_<group>_pct` per group, `receive_kb_s`, `spi_kb_s`, `spi_busy_pct`, `fan_rpm`, `fan_duty_pct`, `wifi_rssi_dbm`, `heap_min_bytes`, `ota_state`, `erase_ms` (interval delta of the GAP1 counter). No since-reset columns: since-reset values belong in Summary as the play's final values.
   - **Frames:** one row per traced frame: play number, `t_play_s`, `time_s` (session), `gap_ms`, `late` (0/1), `capped` (0/1, GAP1), phase.
   - **Events:** one row per event: `time_s`, `clock`, `event` (one name per row, never joined), `detail` (short text), plus the board's values when the event carries a result.
   - **Tasks:** one row per task snapshot, one column per task with its **full** name, CPU %; a task that appears later gets its column (the file is built at the end, so columns are not fixed at start).
   - **Session:** key/value rows: panel version, start and stop time, firmware version and slot, `BENCH INFO` text, clip, update file name, rate cap, stream period, baud, time base if known. **Never the Wi-Fi SSID or any credential**: the report may go to the customer. RSSI and channel are fine.
6. **`report.html`:** one self-contained file (no network, no external scripts or fonts; inline SVG drawn by the panel's own code, no plotting library), readable on a laptop and printable. Contents: the session facts, the Summary and Phases tables, and charts (a)-(d) with the phases shaded on the time axes. For each play, one sentence in plain words generated from the numbers, for example "Install with erase: the picture stood still for 17.0 s during the erase; during the write 29.96 fps, worst frame 46 ms, 0 late, 0 underruns." No SSID or credentials.
7. **Panel:** **Stop** says `Building report…` then `Saved session_<…>: workbook and report`. A **Report** button (next to **Logs**) opens the last `report.html` in the default browser. Settings keep `log_dir`; rename the label from "CSV log folder" to "Session folder".
8. **Fallbacks:** on firmware without the GAP1 fields (`vgap_max_us`, `video_age_ms`, `erase_ms`, `held_ms`) or the new trace events, the columns are empty and the phases use the heuristic. On firmware without the trace, the Frames sheet is empty with one row saying why, and the frame-gap charts are left out. On firmware without the per-task stream, the Tasks sheet says so.
9. **Tests** (unittest, no Qt needed for the report code):
   - Keep the journal, phase analysis, summary numbers and HTML writer in pure-stdlib modules, fully tested without `xlsxwriter`.
   - Replaying the `full1` fixture gives the same phase numbers as its `summary.json` (erase about 17.0 s still picture; write phase about 29.96 fps, 0 late); `pre1` gives no erase phase and 0 still-picture seconds.
   - The workbook test uses `xlsxwriter` and checks the sheets by unzipping the `.xlsx` with `zipfile` (sheet names, header cells, one numeric cell, chart parts present). It is skipped with a clear message when `xlsxwriter` is missing; list it as skipped in your report. The reviewer runs it with `py -3.14`.
   - The HTML file contains no `http://`/`https://` references, and no SSID from the fixture.
   - Replay mode: a recorded session produces both files.
10. **Docs:** replace "CSV session log (Record)" in `docs/demo-gui.md` with the session folder, each sheet's columns and units, the report, the rebuild command and the trace alignment note.

## Boundaries

AGENTS.md rules: one task, no git writes, no hardware, COM ports, flashing or network. Never open `secrets/` or Wi-Fi credential files (`build/wifi-*.json`). `third_party/`, doom_cc35 and `C:/ti` are read-only. Don't edit firmware (`platform/`, `firmware/`, `common/`), `tools/bench_trace.py` (task GAP1 owns them; if the decoder needs a change, describe it in your report), `docs/ROADMAP.md`, other task files or `.theia/`. No new Python dependency other than `xlsxwriter` (already on the owner's PC); nothing from the network.

## Acceptance criteria

- [ ] `scripts/check.ps1` passes. List every **skipped** test.
- [ ] `py -3.14 -m unittest test_demo_gui test_demo_gui_recorder` and the new report tests from `tests/` pass 3 times in a row (Qt suites may skip in your sandbox; say which).
- [ ] `py -3.14 -m tools.demo_gui.report` on a folder built from the `full1` fixture writes `report.html` (and `session.xlsx` where `xlsxwriter` exists).

## Board steps for the reviewer

1. Record, play Video, play "Video + audio + update", Stop: the folder has `journal.jsonl`, `session.xlsx` and `report.html`; Excel opens the workbook without a repair prompt; the charts show the play; Frames has about 30 rows per second of play.
2. The report's sentence for the update play matches the Summary row.
3. Telemetry cost: compare one plain play's `ASSET AV` line (p99 gap, idle) with trace on (recording) and off (not recording).

## Final message format

1. Files changed
2. Sheet list with columns and units; what the HTML shows; how phases appear on charts
3. Example generated sentences from the two fixtures
4. Commands run, with results and skipped tests
5. Board steps and what to expect
6. Risks, and anything `bench_trace.py` should change (for GAP1's owner)

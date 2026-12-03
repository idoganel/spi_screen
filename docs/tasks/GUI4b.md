# Task GUI4b: CSV log review fixes, per-task CPU on the stream at low board cost

**Starting point:** latest commit. Read first: `AGENTS.md`, `docs/tasks/GUI4.md`, `docs/demo-gui.md` (section "CSV session log"), `docs/firmware.md` (the `CC35_SYS_TASKLOG` row and section "SYS TASKS"), `platform/cc35xx/sys_stats.c` (all of it: `sys_snapshot`, `sys_cpu`, `sys_mem`, `sys_tasks_line`, `sys_task`, `sys_stats_command`), `platform/cc35xx/idle.h` (`traceTASK_CREATE`), `common/sys_metrics.c/.h`, `tests/test_sys_metrics.c`, `platform/cc35xx/fan.h`, `fan_console.c`, `tools/demo_gui/` (all of it), `tests/test_demo_gui*.py`, `tools/benchrun.py`, `tools/perfrun.py` (`parse_line`). FreeRTOS in the SDK (read-only): `C:/ti/simplelink_wifi_sdk_10_20_00_39/source/third_party/freertos/` (V10.5.1).

## Why

Review of commit `aa7701c` (GUI4 Record/CSV log, plus the unspecced `CC35_SYS_TASKLOG` firmware line). The recorder core is good and stays. The problems:

1. The firmware sends `SYS TASKNAMES` once per boot and then every 20th line, never on `SYS LOG`. A panel that attaches to a running board waits up to 10 s for names. If Record is pressed in that window, the file takes its columns from `SYS CPU` and a task's column stays empty for the whole file. The replay board sends names at the start of every connection, so the tests hide this.
2. "SYS CPU cuts a task name short (Tmr)" is wrong. The FreeRTOS timer task is `Tmr Svc`. The board prints it whole, and `fields()` on the PC splits at the space. The dashboard has the same bug.
3. The PC uses the sum of all tasks' run time as the window. A deleted task takes its whole run time out of the sum: the interval is lost, or the shares add up to more than 100 %. The firmware prints a second, later clock read as `t` instead of the snapshot's own time.
4. There are two CPU paths while recording (4 Hz `SYS CPU` polling and the stream line), switched by a 1.5 s liveness timer, with two name sources and two `CpuWindow`s. Most of the bugs sit in that glue.
5. `Console.read` parses a `SYS TASKS` line that has an echoed character in front, but returns the raw line. `line_kind()` then calls it a reply, and it lands in the pending command's reply list.
6. `TaskStream` detects a reboot by comparing with the *first* `t`, not the previous one. After a highlight's `SYS RESET`, a later reboot is taken as a 32-bit wrap and the shares become believable garbage.
7. The flag is off by default and not in `CC35_DEMO`, so the image the customer uses has no per-task line. Per-task CPU and fan are empty for every play row.
8. The stream line already carries about 24 values the CSV drops: `spi_bps`, `http_bytes`, `missed`, `late`, `dropped`, `spi_errors`, `min_ring`, frame/video/decode p50/p95/p99/max, `heap_min`. The customer asked for raw data from everything, including throughput and (still open) lost packets.
9. Docs contradict the code: `docs/demo-gui.md` says per-task CPU during a play needs a firmware change; `docs/firmware.md` says `:` is replaced in names (it isn't), that names are sent "at stream start" (only once per boot), and that the kernel cannot skip the stack scan (`vTaskGetInfo(..., pdFALSE)` skips it). The `sys_snapshot` comment says the LOG path never scans stacks; with the flag it does, 4 times a second.

### Owner decisions (2026-12-03)

- **16 MB only.** The 4 MB and lite images are retired. Build and test only `CC35_FLASH_MB=16` (with `CC35_DEMO=1`). Don't spend effort keeping 4 MB builds fitting; don't break them on purpose either.
- Firmware changes are allowed.
- **The measurement must not change the picture.** Board-side cost comes first, even at the price of PC-side code. That is why names travel on their own line, and that stays. The reviewer benchmarks the cost on board #2X after this task, so this task delivers the knobs and the bench script for that run.

## Deliverables

### A. Firmware

1. **Runtime switch.** `SYS LOG <ms> tasks` turns the per-task lines on; plain `SYS LOG <ms>` and `SYS LOG off` turn them off. While off, the stream path takes no task snapshot at all. `SYS LOG <ms> tasks=scan` selects the old snapshot (`uxTaskGetSystemState`, with stack scans) for the benchmark; `tasks` selects the cheap one (item 4). Extend `sys_stats_command` (today it accepts exactly 3 words for `LOG`). Keep `SYS LOG OK` as the reply. An image without the feature must answer `tasks` with an error, not by silently ignoring it.
2. **Build:** the code is compiled into every `CC35_FLASH_MB=16` build (the flag defaults to 1 there, 0 elsewhere). Show the flag in `BENCH INFO` (`tasklog=1`) so the CSV metadata says what the image can do.
3. **Line format.** Names stay on their own line; samples carry per-interval values computed on the board:
   - `SYS TASKNAMES <id>=<name> ...`: sent when the lines are switched on, when the task set changes, and every 20th line (as now).
   - `SYS TASKS t=<ms> dt=<ticks> susp_us=<n> susp_max_us=<n> <id>=<ticks> ...`, printed just before its `SYS t=` line.
     - `<ticks>` is each task's run time **since the previous `SYS TASKS` snapshot**, in run-time ticks (8 us).
     - `dt` is the time between the two snapshots in the same ticks, taken from the snapshot itself (the total run time the snapshot reports, or the clock read inside the suspended section), never a later clock read. `t` also comes from the snapshot.
     - A task that was not in the previous snapshot was created inside the interval: its delta is its whole counter. A deleted task is simply absent.
     - The first snapshot after switching on prints only `SYS TASKNAMES` and sets the base, with no `SYS TASKS` line.
     - Keep the previous counters per task id in a small static array in DMEM (`SYS_RAM`), at most `SYS_TASKS` entries. Report the RAM cost.
     - Factor the delta computation into a pure function in `common/` (no FreeRTOS types) with a host test: new task, deleted task, reordered list, 32-bit counter wrap.
   - Why deltas on the board: the PC needs no unwrap, reboot detection or window guessing, and the window is exact. The extra board work is one id match per task (at most 32 by 32). The benchmark will show whether it matters.
4. **Cheap snapshot (`tasks`).** Inside one `vTaskSuspendAll` section, call `vTaskGetInfo(handle, &status, pdFALSE, eInvalid)` for each handle in the `sys_tasks` registry. That reads run time without scanning stacks.
   - Add a `traceTASK_DELETE` hook next to `traceTASK_CREATE` in `idle.h` that clears the handle from the registry, so a deleted task's handle is never read. Check where FreeRTOS 10.5.1 calls the hook and that nothing can race the walk.
   - In the same suspended section, compare the registry count with `uxTaskGetNumberOfTasks()`. If they differ (registry overflow, a task created before the hook), fall back to `uxTaskGetSystemState` for that line and count the fallbacks in `SYS CPU`'s last line (`tasklog_fallbacks=`).
   - Check the trace-facility config allows `vTaskGetInfo`.
5. **Self-timing.** `susp_us` is how long this line's snapshot kept the scheduler suspended, and `susp_max_us` is the maximum since the lines were switched on. Use the finest timer the firmware already has and say which one and its resolution. If `prof_runtime_ticks()` (8 us) is the finest, say so; don't invent a new timer without checking `docs/chip-limits.md` in both repos. The `sys_log` task's own entry on the line is the logging task's CPU, so no other cost field is needed.
6. **Task names.** One helper sanitizes a task name for every console line that prints one (`SYS CPU`, `SYS MEM`, `SYS TASKNAMES`): whitespace, `=` and `:` become `_`. `Tmr Svc` becomes `Tmr_Svc` everywhere. Check the consumers: the panel's `CPU_GROUPS` prefixes, `benchrun.py`, `perfrun.py`, and the replay fixtures.
7. **Fan on the stream.** Append `fan_rpm=<n> fan_duty=<n>` to the `SYS t=` line (`sys_line_t`, `sys_line_format`).
   - `fan_rpm` is the same quantity `FAN STATUS` reports as its rpm, and `fan_duty` the commanded duty. Take them from the latest 100 ms `fan_stats_sample` reading or the cached status; no new tach read in the stream path.
   - Update `tests/test_sys_metrics.c`. Confirm `perfrun.parse_line`, `benchrun` and the panel accept the added keys.
8. **Comments and docs.** Fix the `sys_snapshot` comment, the "kernel does not let us skip" claim, and the `:` claim.

### B. Panel (`tools/demo_gui/`)

1. **Record flow.** Pressing Record submits a job to the board worker. The worker:
   - sends `SYS LOG 250 tasks`;
   - waits up to 1.5 s for `SYS TASKNAMES`;
   - opens the file with those names as the task columns.

   The button shows `Starting…` meanwhile. Stop sends `SYS LOG 500` (the lines are off). The highlight path's `SYS LOG` after `SYS RESET` keeps `tasks` while recording.
   - If the board rejects `tasks`, record anyway with empty per-task cells and a status note: `This firmware has no per-task stream`.
   - The `record_start` row and the metadata are written on the worker thread.
2. **One CPU source while recording: the task line.** Per-task % = ticks / dt × 100; groups are summed with `cpu_group_of`; `cpu_window_ms` = dt in ms.
   - Delete the 4 Hz `SYS CPU` polling (`RECORD_CPU_POLL_SECONDS`), `tasklog_live`, the cumulative-average fallback (`cpu_tasks`, `cpu_task_names` if unused), and `TaskStream`'s unwrap and reboot logic.
   - While recording, the dashboard's CPU card is fed from the same task line (it then also updates during a play), and the 1 Hz `SYS CPU` poll pauses.
   - When not recording, the dashboard works as today.
3. **Fan from the stream.** While recording, the fan columns (and the fan card) come from `fan_rpm`/`fan_duty` on every `SYS t=` row, also during a play, through the same median filter. The 4 Hz `FAN STATUS` poll pauses while recording. `fan_rpm_raw` stays the unfiltered value, and `fan_age_ms` is then about 0. When not recording, behaviour is as today.
4. **All stream values.** The existing columns keep their names and meaning. Add:
   - per-interval deltas of the board counters: `board_late`, `board_dropped`, `board_missed`, `board_spi_errors`, `board_over33`, `board_periods`, `board_http_bytes`, and `http_kb_s` (`board_http_bytes` over the interval; decimal KB, as the panel uses elsewhere);
   - the cumulative values as `<name>_since_reset`: `spi_pct`, `spi_bps`, `p50_us`, `p95_ms`, `p99_us`, `max_us`, `video_p50_us`, `video_p95_us`, `video_p99_us`, `video_max_us`, `decode_p50_us`, `decode_p95_us`, `decode_p99_us`, `decode_max_us`, `min_ring`, `gap_us`;
   - `heap_min` (minimum ever) and the self-timing `telemetry_susp_us` and `telemetry_susp_max_us`.

   Missing is an empty cell, never a negative delta (as GUI4). Keep the column list in one place in `recorder.py`. Document every column in `docs/demo-gui.md`, with which are per interval and which are since the board's last `SYS RESET`.
5. **Fixes:**
   - `Console.read` returns the stripped `SYS TASK…` text (review item 5), with a test.
   - Task names that map to the same column have their shares **summed**, not overwritten.
   - The Record button shows `mm:ss`.
   - Metadata lines are in GUI4 §4 order (`panel` first).
   - Check what happens to an open recording when Settings are saved or the worker restarts. It must end with the usual `Saved N rows…` status, never silently.
6. `TaskStream` becomes a small names-plus-sample joiner. It holds a sample back only until its ids have names, then returns per-task % over `dt`.

### C. Replay and tests

- The replay board must behave like the new firmware:
  - `SYS LOG <ms> tasks` sends names immediately, then `SYS TASKS` lines with `dt` and per-interval ticks;
  - names follow the firmware rules (on enable, on change, every 20th line), **not** once per connection;
  - `fan_rpm`/`fan_duty` appear on `SYS t=`;
  - **stream lines continue during an `ASSET PLAY`** (the real board streams during playback);
  - a board without the feature answers `tasks` with an error.
- Tests (Python):
  - a panel that connects to an already-streaming board records with full columns;
  - a deleted task and a new task;
  - play rows of a highlight have per-task CPU, groups and fan filled;
  - `Tmr_Svc` everywhere;
  - collision summing;
  - the echo-prefixed line stays out of command replies;
  - `tasks` rejected still records;
  - every stream value lands in its column;
  - the offscreen test records **one whole highlight** and checks the file (play rows, events, per-task cells).
- Tests (C, host): the delta function, the name sanitizer, and `sys_line_format` with the fan fields.

### D. Bench script for the reviewer: `tools/telemetry_cost.py`

The reviewer runs it on board #2X right after this task, so make it complete and easy to run: `py -3.14 tools/telemetry_cost.py --port COM17 [--runs 3] [--clip v_real]`.

- **Modes** (each run starts with `SYS RESET`):
  1. `log1000`: `SYS LOG 1000`, the low-cost reference.
  2. `log250`: `SYS LOG 250`.
  3. `tasks`: `SYS LOG 250 tasks`.
  4. `tasks_scan`: `SYS LOG 250 tasks=scan`.
  5. `syscpu4hz`: `SYS LOG 250` plus `SYS CPU` every 250 ms. This is the panel's GUI4 path; it is idle only, because `ASSET PLAY` blocks the console. The script says so.
- **Scenarios:** idle for 10 s, and `ASSET PLAY <clip>` with audio for its full length (30 s for `v_real`). `--runs` runs per mode and scenario.
- **Reported per run, then mean and min–max per mode:**
  - CPU: idle % per interval (from `idle_ticks`/`t` deltas), and `sys_log` task CPU % where the task line exists;
  - frames: frames and video frames, `over33`, `over50`, `late`, `missed`, `dropped`;
  - audio: `underruns`, `min_ring`;
  - frame times: frame p99/max, video p99/max, decode p99/max;
  - snapshot cost: `susp_us` mean/max and `susp_max_us`;
  - stream interval: mean, min and max.
- **Output:** a Markdown table on stdout and a CSV in `build/telemetry_cost/`.
- Reuse `benchrun`/`perfrun` helpers and `serial_config` for the baud. Test it against a fake port or the replay board, since you have no hardware. It must refuse to run on a lite or 4 MB image, using `BENCH INFO`.

### E. Docs

- `docs/demo-gui.md`: rewrite the CSV section to match the code.
  - Per-task CPU and fan now come from the stream, also during a play.
  - Give the full column list with units and per-interval vs since-reset.
  - Give the right test command: the one that works from this repo, `cd tests; py -3.14 -m unittest test_demo_gui test_demo_gui_offscreen test_demo_gui_recorder`. Check it.
- `docs/firmware.md`: update the flag row and the "SYS TASKS" section (format, runtime switch, cheap snapshot, self-timing, the RAM and flash cost from `memmap.py`). Mark the old A/B table as "previous format (aa7701c)"; the new numbers come from the reviewer's board run.
- If the `traceTASK_DELETE` hook or `vTaskGetInfo` use counts as working around SDK behaviour, add or update the entry in `docs/software-limitations.md` (AGENTS rule 11). If `traceTASK_CREATE` already has one, update that entry.

## Boundaries

- AGENTS.md rules apply: one task, no git writes, no hardware, COM ports, flashing or network. Never open `secrets/`. `third_party/`, doom_cc35 and `C:/ti` are read-only. Rule 9 (antivirus) applies.
- Don't edit `docs/ROADMAP.md`, `docs/tasks/*.md`, the plan files at the repo root, or `.theia/`.
- Firmware builds: unsigned only, 16 MB demo preset, with a version **below 0.6.0.0** so the demo's update files still install on a board flashed with it:
  `scripts/build-fw.ps1 -Unsigned -MakeVariables 'CC35_FLASH_MB=16 CC35_DEMO=1 VERSION=0.5.0.1'`.

## Acceptance criteria

- [ ] `scripts/check.ps1` passes (including the new host C tests).
- [ ] The 16 MB demo build above succeeds with 0 warnings in our files. Report flash and RAM against the same build of the starting commit (`python tools/memmap.py --map A --variant a --map B --variant b`).
- [ ] All GUI tests pass with the documented command; the count is reported.
- [ ] With the lines switched off, the stream path takes no task snapshot (show the code path).
- [ ] No `printf` in per-frame paths; the stream lines stay in the `sys_log` task.
- [ ] `tools/telemetry_cost.py` runs end to end against the fake/replay board and prints the table.

## Final message format

1. Files changed
2. Firmware: line format as implemented (with one example of each line), snapshot method, timer used for `susp_us` and its resolution, RAM/flash cost
3. CSV column list as written (to send to the customer)
4. Commands run, with results (check.ps1, build, tests with counts)
5. Exact board steps for the reviewer: the build command, the flash command, the `telemetry_cost.py` command, and what each mode should show if the design is right
6. Risks, and anything found that needs a separate task

## Review round 1 (2026-12-03)

The first run is in this worktree, uncommitted. The firmware, recorder and panel logic are accepted. Fix only the points below, keep everything else as it is, and run the same checks.

1. **`scripts/check.ps1` fails on the reviewer's machine.** The ctest suites `demo_gui_replay` and `demo_gui_offscreen` run the GUI tests, and PySide6 is installed there. In your sandbox they were the two skipped tests, so "check passed" did not cover them. Two tests fail, 2 runs out of 3, and both pass when run alone (on master all 3 runs pass):
   - `test_demo_gui.ReplayTests.test_flash_highlight_and_play_then_ram_and_back_without_reupload`: the summary is `Played from flash` instead of `Flash · 150 KB/s · 30.0 fps · 0 dropped · audio OK`.
   - `test_demo_gui_offscreen.WindowTest.test_replay_buttons_and_signal_delivery`: the silent flash highlight ends with `Played from flash. Video ended before the update started.`

   Cause: the old transcript put the `SYS t=` rows at fixed offsets into each `ASSET PLAY`. The new `ReplayPort` streams on a wall-clock phase set by the last `SYS LOG`, so a 1–2 s replay clip can get too few video samples (`advance()` needs a first video sample, then one more after `overlap_delay`, before the update starts). Make the replay deterministic again: on `ASSET PLAY`, restart the stream phase from the play's start (first row one period after it), as the transcript did. Don't change the panel's play or update logic, and don't loosen the tests. `test_demo_gui` runs in your sandbox: run it 5 times in a row and report 5 passes. The reviewer runs the Qt suite.
   - In your final message, list every test that was **skipped** in each check, not only the pass count.
2. **Record pressed during a play waits for the whole play.** `record_start` is queued behind the running `ASSET PLAY` (the console is blocked, so `SYS LOG` cannot be sent), and the button shows `Starting…` for up to a minute. Disable Record while a play or update job is running, with the tooltip `Recording can start when the video ends.` Stopping during a play stays as it is (it works).
3. **`tools/telemetry_cost.py`: interleave the runs.** Today each mode's runs follow each other (A A A B B B …), so drift (temperature, fan, flash state) lands on one mode. Order them round by round: for run 1, every mode; then run 2, every mode; and so on, per scenario. Keep the report grouped by mode.
4. **Start failure wording.** A failed start shows `Recording stopped: <reason>`. Use `Could not start recording: <reason>`.
5. **The saved notice.** `window.py` protects the `Saved N rows…` status by ignoring three hard-coded status strings. Replace that with a flag: after `record_saved`, worker status messages don't overwrite the notice until the next user action (any button, Record, Settings) or 15 s, whichever comes first.
6. `docs/demo-gui.md`: say that `counters_reset` now also marks a highlight start (the board's `SYS RESET`), not only a dropped interval.

Final message: the same 6 sections, short. Say what changed since the first run.

# Task GUI6: board-side upload speed, smoothness tile, update facts, quiet console

**Starting point:** latest commit (after GUI5). Read first: `AGENTS.md`, `docs/tasks/GUI5.md`, `docs/tasks/GUI4c.md`, `docs/demo-gui.md`, `tools/demo_gui/` (all of it), `tests/test_demo_gui*.py`, `common/sys_metrics.c` (the `SYS t=` fields and which are cumulative since `SYS RESET`).

## Why

These are the remaining items from the 2026-12-03 panel review that the owner accepted. The customer wants to judge the chip: throughput, smoothness and OTA state, not only fps. The values are already on the board's stream, and the dashboard doesn't show them.

## Deliverables

1. **Transfer progress and rate from the board's byte count.** GUI4c's 32 KiB send buffer works on loopback but not on the owner's PC. Board #2X, 2026-12-03: a 4.77 MB verify-only upload reported "all sent" after 0.02–0.05 s with and without the buffer, while the board took 19–24 s to receive it (board `kb_s` 194–247). A packet capture on the PC's Ethernet link (the PC reaches the board through the router over wired gigabit) shows the PC sending at the board's pace (about 230 KB/s, at most 23 KB in flight). The board advertises a TCP window of at most 2,920 B, with zero-window pauses. So the megabytes Python "sent" sit in Windows' TCP send queue on the PC. `SO_SNDBUF=0` still let 2.4 MB queue at once. The owner saw the same on another PC without antivirus, so this is ordinary Windows behaviour, not a local quirk. Keep GUI4c's buffer (harmless; it costs no throughput), but take every progress figure from the board:
   - **Network card:** the Upload speed chart and number come from the stream's `http_bytes` delta per interval (decimal KB/s), labelled **Board receive rate**. Outside transfers the chart shows the real traffic, which is usually 0. "last transfer" keeps the board's result `kb_s`.
   - **Update card:** during a transfer, the progress bar, speed, ETA and the Download → Authenticate step use the board's bytes since the transfer started (`http_bytes` at start subtracted, clamped to the file size; HTTP headers and status polls are a negligible excess). "Waiting for board verdict…" appears only when the board's count reaches the file size or the HTTP reply arrives.
   - **CSV:** `xfer_sent_bytes`, `xfer_kb_s` and `ota_state` (`downloading` → `authenticating`) follow the same board count. Add `xfer_pc_sent_bytes` with the PC-side value for diagnosis.
   - Pack uploads (`POST /pack`) the same way.
   - Fallback when the stream has no `http_bytes` (old image): today's PC-side progress, with a tooltip saying the figure is the PC's.
   - Test with a replay board whose HTTP side accepts the whole upload at once, as on the owner's PC, while its stream `http_bytes` grows at the capped rate: progress must follow the stream.
2. **Display card: smoothness, and an Audio tile that says something.** Owner, 2026-12-03, looking at GUI5 on the board: "I don't see the fps p99 etc, and the audio-OK box doesn't tell anything".
   - **Frame timing tile** (replaces or extends Dropped frames, whichever fits 1280×720 better):
     - **frame time p99** for the current play, from `video_p99_us`, in ms, with the 33.3 ms frame budget as context (for example `p99 25.7 ms of 33.3`);
     - **late frames** from the `late` delta, and dropped as today.

     Between plays, show the last play's values, marked as such ("last play").
   - **Audio tile** (replaces "Audio OK / Idle"):
     - **state:** `Playing 44.1 kHz stereo` while `i2s_running`, from the clip's audio entry in `ASSET LIST` (`44100x2`), or `Idle`;
     - **underruns** this play (`underruns` delta), red when above 0;
     - **buffer low-water mark:** `min_ring` as a share of the ring (for example `buffer min 3/4`, or a small bar), so the audience sees how close the audio came to running dry. Read `AUDIO_I2S_RING` and how the build reports it. If the ring size isn't on `BENCH INFO`, add it there (`audio_ring=<n>`), which is a one-line firmware change.
   - Keep the Display card readable at 1280×720, 1366×768 and 1920×1080. Codex cannot render Qt. Describe the intended layout in your report, and the reviewer runs a visual pass.

   The percentiles on the stream count since the last `SYS RESET`, and today only highlights reset. **Send `SYS RESET` before every play** (the plain Video button too), with the `counters_reset` event in the CSV as for highlights, so "this play" is what the tile shows. Between plays the tile shows the last play's values, marked as such.
3. **Firmware update card: result facts.** After a verify or install, in the card's empty space, one line built from the result, the transfer and the stream:
   - file size, transfer time, average rate;
   - board CPU during the transfer (the Wi-Fi + Update groups' average);
   - dropped frames during the transfer if a video was playing;
   - for an install, the board's erase/write times if the result JSON carries them (check `siv_push`/`/ota` result fields). Don't invent any.
4. **Engineering console: stream lines hidden by default.** `SYS t=`, `SYS TASKS` and `SYS TASKNAMES` lines don't go to the console pane. A **Show stream** checkbox shows `SYS t=` rows again, rate-limited to 1 per second. **Copy log** copies what is shown.
5. **Replay and tests:**
   - a play starts with `SYS RESET`;
   - the smoothness values match the stream;
   - the receive-rate chart follows `http_bytes`;
   - the update facts line text for verify and install;
   - stream lines are absent from the console pane until the checkbox is on;
   - everything fits at both sizes.
6. **Docs:** `docs/demo-gui.md` for each item.

## Boundaries

AGENTS.md rules: one task, no git writes, no hardware, COM ports, flashing or network. Never open `secrets/` or Wi-Fi credential files. `third_party/`, doom_cc35 and `C:/ti` are read-only. Don't edit `docs/ROADMAP.md`, other task files or `.theia/`. If deliverable 2 needs the `BENCH INFO` line, build unsigned: `scripts/build-fw.ps1 -Unsigned -MakeVariables 'CC35_FLASH_MB=16 CC35_DEMO=1 VERSION=0.5.0.3'`.

## Acceptance criteria

- [ ] `scripts/check.ps1` passes. List every **skipped** test.
- [ ] `py -3.14 -m unittest test_demo_gui test_demo_gui_recorder` from `tests/` passes 3 times in a row.
- [ ] If the firmware changed: the 16 MB demo build has 0 warnings in our files.

## Board steps for the reviewer

1. Highlight with update: Board receive rate about 180–250 KB/s during the transfer; smoothness tile shows p99 about 26 ms, late 0, and the audio buffer level. After the result, the facts line shows size, time, rate, CPU and drops.
2. Plain Video: the tile resets at the start of the play.
3. Engineering: no stream lines in the console; **Show stream** shows 1 per second.

## Final message format

1. Files changed
2. What each card shows, with one example line of the update facts
3. Commands run, with results and skipped tests
4. Board steps and what to expect
5. Risks

# Task GAP1: frame gaps on a hardware clock, trace and gap agree, erase on the stream

**Starting point:** latest commit. Read first: `AGENTS.md`, the section "Install while a video plays" in `docs/benchmark-experiments.md` (board results 2026-12-04, including the two measurement problems at its end), `platform/cc35xx/av_player.c`, `platform/cc35xx/asset_player.c` (`asset_player_frame_stats`), `platform/cc35xx/sys_stats.c` and `.h`, `platform/cc35xx/prof.c`, `common/sys_metrics.c` (the `SYS t=` line), `platform/cc35xx/ota/ota_verify.c` (`siv_app_flash_pause/resume`), `firmware/siv_demo/app/siv_fwu.c` (`siv_fwu_start`), `tools/bench_trace.py`, `tests/test_av_player.c`, `tests/test_sys_metrics.c`.

Reference data from the board (read-only, git-ignored, in the main repo, not in your worktree): `C:/Users/ido42/Documents/Repos/spi_screen/build/bench/install-av-2026-12-04/` (`full1`, `pre1`: `console.log` with host timestamps, `trace.csv` decoded by `bench_trace.py`, `summary.json`; `install_av.py` is the script that made them).

## Why

On 2026-12-04 the board played `v_real` while a 4.75 MB update was installed. The whole-slot erase held the picture for 17 s (the trace's RTC timestamps show it). The play result line reported `gap_us_max=1882512` and `over50=1`: the board's own gap counter missed 15 s of the freeze.

- The frame period is timed with `prof_cycles()` (`av_player.c`, about line 237). If the time base is the SysTick fallback (`TIMEBASE source=2`), it loses the ticks that each sector erase masks (about 9 ms × 1,649 sectors ≈ 15 s). `sys_tasklog_snapshot` already avoids SysTick for the same reason. The trace stamps with RTC `TIME1U`, which kept running.
- The trace stores the time of the `sys_stats_video` call, while the period uses `stamp` (a SKIP-only frame is stamped at `frame_start + latency`). At the second frame of every loop the trace shows a 58 ms gap where the period shows 33 ms.
- The trace value field is 24 bits, so a period over 16.7 s is stored as 16.7 s. The 17 s freeze just crossed it.
- The 4 Hz stream has only since-reset counters for gaps, so a recording cannot tell *when* a hitch happened, and nothing on the stream says the player is held for an erase.

The owner wants the board's numbers to be right before the panel's new report (task GUI7, run in parallel) relies on them. GUI7 uses the exact field and event names below; don't rename them.

## Deliverables

1. **Frame periods on the RTC microsecond clock.** In `av_player.c` and `asset_player.c`, the completion stamp and the period come from `HWREG(RTC_BASE + RTC_O_TIME1U)` (the trace's clock), through one helper in `sys_stats` (for example `sys_stats_now_us()`), not from `prof_cycles()`. Keep the SKIP-only rule (stamp at `frame_start + previous latency`), with `frame_start` and the latency on the same µs clock. Unsigned 32-bit subtraction handles the 71-minute wrap. Work, decode and SPI-wait times stay on `prof_cycles` (they are short; say in a comment that they can under-read when an erase masks IRQs inside a frame).
2. **The trace stores the same stamp as the period.** `sys_stats_video` gets the stamp, and the `frame_done`/`late_frame` record's time is that stamp, so `record.time - previous.time == record.value` for consecutive frames of a play (except across a capped value). A SKIP-only stamp can be later than the next non-frame record, so the trace is no longer strictly time-ordered: `tools/bench_trace.py` sorts by time (stable) before it computes anything, and says so in its docstring.
3. **Periods over 16.7 s.** Keep the 24-bit value. `0xffffff` means "at least 16.7 s". `bench_trace.py` then takes the gap from the timestamps and marks it (a `capped` column or flag in its CSV). `sys_gaps_add` and the play line's `gap_us_*` fields must carry the real value (check the histogram's top bucket and the `sum_sq` overflow flag with a 17 s value).
4. **Erase on the trace and the stream.** Around the slot preparation that `siv_app_flash_pause()`/`siv_app_flash_resume()` bracket (product image, `CC35_OTA_INSTALL`):
   - new trace types appended to the enum and to `bench_trace.py` `TYPES`, in this order: `erase_start` (value 0) and `erase_end` (value = erase ms, capped);
   - a since-reset counter `erase_ms` (total ms spent in that bracket), cleared by `SYS RESET`.
   Note that `CC35_ERASE_AUDIO` builds skip the audio pause but still erase; the bracket must still count.
5. **Three fields appended to the end of the `SYS t=` line** (append only; existing fields and order unchanged):
   - `vgap_max_us`: the longest video frame period completed since the previous **periodic** stream line (0 if none). Only the periodic `SYS LOG` line resets it; `SYS STATS` on demand prints it without resetting.
   - `video_age_ms`: ms since the last video frame completed, while a play is active (between `sys_stats_play_begin` and `sys_stats_play_end`); 0 outside a play. This lets the panel show a held picture while it happens, not only afterwards. Check that `av_player.c` calls `sys_stats_play_begin` (only `asset_player.c` does today); add it if missing.
   - `erase_ms`: the counter from deliverable 4.

   Check `sys_text[1024]` and any other line buffer still fit the longest line with margin, and that the console parser tests still pass.
6. **Play result line:** append `held_ms=<n>` to `sys_stats_play_format`: the sum of frame periods longer than 100 ms in this play, in ms (the time the picture stood still beyond normal pacing). Keep all existing fields.
7. **Host tests:**
   - `test_av_player.c` (or a new test): a fake µs clock and a fake cycle clock that stalls during a simulated 17 s erase. The period reported to `sys_stats_video` is 17 s; the SKIP-only stamp rule still gives 33 ms periods around a held frame.
   - `test_sys_metrics.c`: the three new fields formatted and parsed; `vgap_max_us` resets on the periodic line only.
   - A Python test for `bench_trace.py`: out-of-order frame stamps are sorted, a capped value is replaced from timestamps and flagged, the new event types decode. Build its input with the encoder logic in the test, not from board files.
8. **Docs:** the `SYS t=` field list (find where `over50`/`video_p99_us` are documented: `docs/firmware.md`, `docs/hardware-profile.md`; not `docs/demo-gui.md`, which task GUI7 rewrites) and the `TRACE` description get the new fields, the new events, the clock used for periods, and the 16.7 s rule. In `docs/benchmark-experiments.md`, add one line under the "board's frame-gap counter misses the freeze" bullet: "Fixed in GAP1 (board result pending)". Don't change the measured numbers.

## Boundaries

AGENTS.md rules: one task, no git writes, no hardware, COM ports, flashing or network. Never open `secrets/` or Wi-Fi credential files. `third_party/`, doom_cc35 and `C:/ti` are read-only. Don't edit `docs/ROADMAP.md`, other task files, `tools/demo_gui/` (task GUI7 owns it) or `.theia/`. `docs/software-limitations.md`/`docs/chip-limits.md` only if you add an SDK workaround or hit a chip limit (AGENTS rules 10-11). Build unsigned only.

## Acceptance criteria

- [ ] `scripts/check.ps1` passes. List every **skipped** test.
- [ ] `scripts/build-fw.ps1 -Unsigned -MakeVariables 'CC35_FLASH_MB=16 CC35_DEMO=1 VERSION=0.5.0.4'` builds with 0 warnings in our files.
- [ ] The default product build (`scripts/build-fw.ps1 -Unsigned`) still builds with 0 warnings and passes its memory audit (64 KiB headroom floor). Give the DTCM/DMEM/image size change for both builds.
- [ ] No `printf` added to a per-frame path.

## Board steps for the reviewer

1. Boot line: record `TIMEBASE source=` (1 = CYCCNT, 2 = SysTick fallback). This confirms or rules out the cause.
2. Plain play `ASSET PLAY v_real 1`: `over50=0`, `gap_us_p99` about 34.7 ms as before, `held_ms=0`; trace: no 58 ms gap at the second frame of a loop; trace gaps equal the period values.
3. Install during a play with an erase (the `full` mode of `install_av.py`): `gap_us_max` about 17,000,000, `held_ms` about 17,000; one stream line with `vgap_max_us` about 17,000,000 and `erase_ms` growing by about 17,000; `video_age_ms` rising during the freeze; trace `erase_start`/`erase_end` around the freeze.
4. Telemetry cost unchanged: `sys_log` task CPU on the stream before and after.

## Final message format

1. Files changed
2. Clock used for each measured time after the change, and why
3. New `SYS t=` line example and new play-line example
4. Commands run, with results, sizes and skipped tests
5. Board steps and what to expect
6. Risks

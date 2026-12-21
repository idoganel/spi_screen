# UP1: can the demo stay up for a day? (audit + soak logger, no firmware changes)

## Starting point

- Latest commit on `master`, which is 0.6.1.0 with CPU2 merged. Read `AGENTS.md` (all rules), `docs/PLAN.md`, `docs/demo-qa.md`, `docs/TODO.md`, `docs/cpu-audit.md` (latest board tables), `docs/assets.md` (pack lifetime, the reset table near "Watchdog / fault reset"), `docs/siv-ota.md` (trial, accept, rollback), `docs/audio.md`, `docs/led-poc.md`, `docs/demo-gui.md`, `docs/memory-map.md`, `docs/chip-limits.md`, `docs/software-limitations.md`.
- Read-only references: `C:/Users/ido42/Documents/Repos/doom_cc35/` (its `docs/chip-limits.md`) and everything under `C:/ti/` (SDK and FreeRTOS sources: what really happens on a hard fault, on Wi-Fi loss, when the heap runs out).

## How the demo is used

The board goes to a show. It stays **powered and running all day**, plugged in the whole time. Most of the day it sits on its idle screen, the fan screen, with the LED ring on. **Now and then** someone gives a demo to a group: a few minutes of activity, then idle again. A burst can be:

- plays of the demo clips (A/V, looped);
- fan speed changes and knob use;
- LED effects;
- maybe an upload or a firmware install over Wi-Fi from the demo panel (`tools/demo_gui`) on the demo PC.

Staff may also pull the plug and power it back on. The show Wi-Fi is likely crowded and may drop. The demo PC may sleep.

The owner wants to know **what would make it fail, freeze, slow down or look wrong after hours of this**, and what to change. **Flash wear is low priority:** the board doesn't write flash continuously. Only flag it if something writes flash on a timer or on every UI action.

## Boundaries

- **No change to any existing source, config, script or doc**, with one exception: you may add one `add_test(...)` line to `CMakeLists.txt`, next to `perfrun_fake_serial`, for the new test.
- The only files you create:
  - `docs/uptime-audit.md`;
  - `tools/soak_log.py`;
  - `tests/test_soak_log.py`;
  - throwaway files under `build/up1/`.
- No git writes. No hardware, COM ports, flashing, debug probe or network. Never open any `secrets/` folder.
- `third_party/lvgl/` and `C:/ti/` are read-only.
- `AGENTS.md` rule 9 (antivirus): no large inline PowerShell, and never copy or rename an executable and run the copy.

## What to look at (at least)

1. **Time and counters.** Every 32-bit counter in the firmware, with its rate and wrap time: µs counters wrap after 71.6 min, ms after 49.7 days, FreeRTOS ticks, and the run-time stats counter behind `SYS CPU`. Find comparisons or subtractions that break at a wrap: deadlines, A/V sync, the fan RPM and fps stats, LED timing, the audio watchdogs, HTTP timeouts, the RTC tick. Check whether `SYS CPU` and the panel's CPU figure are still right after hours. Find accumulators that saturate or overflow.
2. **Memory over time.** The FreeRTOS heap: free and minimum-ever, and fragmentation from repeated Wi-Fi/HTTP sessions, uploads and installs. The LVGL pool (64 KiB): scene switches, plays and overlays, objects or styles created per event and never freed. Task stacks near their high-water mark. Sockets or buffers not released on an aborted HTTP request. Anything allocated per play, per upload or per panel poll.
3. **Wi-Fi at a show.** What happens when:
   - the AP disappears and comes back;
   - a DHCP lease renewal fails;
   - a client disappears mid-request or mid-upload;
   - the panel polls a board that is rejoining.

   `docs/TODO.md` item 4 (Wi-Fi join stall) is relevant. Does the board ever stop retrying? Can a stuck HTTP session block the next one? Does the UI keep working while Wi-Fi is down?
4. **Faults and recovery.** No watchdog is used today (`docs/assets.md`). What does a hard fault, a heap-allocation failure or a FreeRTOS assert do on this image: hang with the last frame on screen, or reset? What survives a reset or a power cycle: is the demo pack in PSRAM or flash, are settings kept, and does the board boot straight into the demo with no PC? What would adding a watchdog take on this SDK, and what must it not trip on? The SDK masks IRQs for flash erase (chip-limits #8, about 7.5 s for an install erase).
5. **OTA state.** Can the board be left in a trial image that rolls back on the next power cycle, as happened with 0.6.0.9 on 2026-12-20? How would staff see that? Is there anything that should refuse a trial state at boot or show it on screen?
6. **Display, fan, LEDs, audio, heat.** Hours on a static or near-static fan screen: LCD image retention, and whether a backlight dim or a slow drift on long idle is worth it. LED ring brightness and current all day. The fan's own behaviour and its idle duty. The audio amp idling. Recovery paths for SPI0 shared by the flash and the LEDs, for I2S errors and for the fan tach. What happens after thousands of plays or LED mode changes.
7. **Bursts.** Repeated play/stop/play, loop start/stop, upload while idle, install then reboot. Find state that isn't reset between bursts: counters, flags, the "upload pending" and "stop requested" style flags, LED overlays, audio state. You may stress state machines with host tests under `build/up1/`.
8. **The demo PC side.** `tools/demo_gui` running all day:
   - memory or thread growth;
   - log or recorder files that grow without bound;
   - reconnecting after the board reboots;
   - Windows sleep or USB selective suspend dropping the COM port;
   - what the panel shows when the board is gone and comes back.
9. **Flash writes** (low priority, as above): just list what writes flash and when.
10. **The simulator.** If `spi_sim` can run the live UI faster than real time without code changes, use it under `build/up1/` to look for LVGL pool growth over many simulated hours and scene cycles. If it can't, say what would be needed. Don't change the sim.

Point at code. Separate what you can show from the code, including a wrap you can compute, from guesses. Don't list style issues.

## Deliverable 1: `docs/uptime-audit.md`

Written for the owner, an embedded engineer. Start with a ranked table: ID (D1, D2, …), risk, when it bites (minutes/hours/days, or which burst), what staff would see at the show, likelihood, fix size (S/M/L).

For each finding:
- file and lines, SDK files included;
- the mechanism, with numbers (wrap times, bytes per event, events per day);
- the proposed fix and its risk to the chip rules in `AGENTS.md` rule 7, A/V timing and CPU (CPU is the demo's main figure: say the cost in points);
- how to check it on the board with existing console commands or the new logger.

Then add:
- **A recommended minimum change set** to make a full show day safe, in order.
- **A board soak plan** for the demo PC: an overnight run with `tools/soak_log.py`, idle with periodic bursts. Give the exact commands, what to read in the log in the morning, and the pass criteria.
- **"Checked, fine"**: what you looked at and ruled out.

## Deliverable 2: `tools/soak_log.py` (host only)

A serial logger for long runs, built on what `tools/cpu_bench.py` and `tools/console.py` already do (port open at the console baud, command and reply parsing).

- Every `--every` minutes (default 5), it records `BENCH INFO` (uptime, version, slot or trial state if shown), `SYS MEM`, `SYS TASKS` (stack high-water), `SYS CPU`, `WIFI STATUS`, `LV STATS`, `LED STATUS` and `FAN STATS`, using whichever of these exist and reply. Check every command in the firmware source first. Write the raw replies plus parsed numbers as JSON lines to `--out` (default `build/soak/<date>.jsonl`).
- `--burst-every N` (minutes, optional) runs a demo burst: `ASSET PLAY <clip> <loops>`, a fan step and back, an LED mode change and back. Use commands that exist and wait for completion as `cpu_bench.py` does. Every burst is logged with its result (frames, late, underruns, errors).
- It **detects a board reset**: uptime going backwards, a boot banner, or the port vanishing and coming back. It reconnects, logs the event with a timestamp and keeps going. It survives the COM port disappearing for minutes.
- A `report` subcommand reads a `.jsonl` file and prints a short markdown summary:
  - resets;
  - minimum free heap and LVGL pool over time, with a trend per hour;
  - the lowest stack high-water per task;
  - Wi-Fi drops;
  - burst failures;
  - any counter that went backwards.
- **Measurement cost:** the polls must not change what they measure. Say the cost of one poll round on the board (console time, CPU) and keep the default interval where the cost is negligible. The demo panel talks to the board over Wi-Fi. Check whether it also needs the serial port, and say whether the panel and the logger can run at the same time.
- Restores the board as found at exit: `LV RESUME` if the logger paused LVGL, `LED AUTO`, `FAN 0` or the duty it found.

`tests/test_soak_log.py`: fake-serial tests in the style of `tests/test_perfrun.py` covering parsing, reset detection, reconnect, a burst and `report` on a canned log. Register it with one `add_test` line.

## Acceptance criteria

- [ ] `docs/uptime-audit.md` has the ranked table, the findings, the minimum change set, the soak plan and the "checked, fine" list.
- [ ] `git status` shows only the new files and the one `CMakeLists.txt` line, plus ignored files under `build/`.
- [ ] Every finding has a file and line reference and a way to check it on the board.
- [ ] `python -B tools/soak_log.py --help` works; the new test passes.
- [ ] `powershell -ExecutionPolicy Bypass -File scripts/check.ps1` passes.

## Final message format

1. Files written or changed.
2. Top findings (ID, one line each, when it bites, fix size).
3. The recommended minimum change set, in order.
4. Host experiments you ran (sim, stress) and their results.
5. Exact soak commands for the demo PC, and what to expect.
6. What you could not determine without the board.

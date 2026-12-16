# Task GUI8: the looping video ends with the install, and Stop always works

**Starting point:** latest commit (it imports Loop, Pre-erase and install-during-loop from the owner's other PC). Read first: `AGENTS.md`, `docs/demo-gui.md`, `tools/demo_gui/workers.py` (`submit`, `tick`, `stop_play`, `request_live_install`, `wait`, `refresh_status`, `idle`, `play`), `tools/demo_gui/window.py` (`refresh_controls`, `request`, `stop_clicked`, `reboot_clicked`, `send_update`, `receive`), `tools/demo_gui/protocol.py` (`Console.read`, `Console.command`), `tools/packpush.py` `stop`, and `tests/test_demo_gui.py`, `tests/test_demo_gui_offscreen.py`.

**Boundaries:** PC panel only: `tools/demo_gui/`, `tests/test_demo_gui*.py`, `docs/demo-gui.md`, and the GUI8 row in `docs/ROADMAP.md`. No firmware changes. No git writes, no COM ports, no network, never open `secrets/`.

## Goal

**Loop** plays the clip up to 1000 times, and **Install** can be pressed while it plays. Seen by the owner on the board:

- The install finishes and Reboot appears, but the video plays on until someone presses Stop, so the update looks slower than it was.
- Stop sometimes fails, and then nothing ends the video (up to 80 minutes).

After this task a successful install ends the loop by itself, Stop is retried until the play ends, and the controls show only what works during a play.

## Deliverables

1. **A successful install ends the loop.** When the install started during the loop returns `ok` and `staged`, the worker ends the play through the same path as Stop. The result line and facts appear at once, as today. The final status tells the presenter what happened and what is next, for example `Install complete. Reboot to start the trial.`, not `Video stopped.` Record a recorder event saying the install ended the play.
2. **A failed install keeps the loop playing and can be retried.** Tell the window when a live install ends (a new event or an existing one, your choice). On failure the window clears `live_busy`, Install is enabled again during the same loop, and the status gives the reason. A second attempt in the same loop must work in the worker too. If the user pressed Stop during the failed install, the loop still ends.
3. **Stop is retried until the play ends.** Today `stop_play` gives up on the first answer that isn't 200, and `stop_sent` blocks every later attempt.
   - Retry after HTTP 409, a timeout, or any other transient error, with a short pause between tries, until the board answers `playing=1`, the play ends, or the panel closes.
   - `playing=0` still means the board has not started the play yet: retry.
   - A 404 still means "no stop route" for an ordinary video or highlight (`Stopping after this loop…`). In a loop the route was probed before the play, so treat a 404 as transient there too.
   - After a few failed tries show that Stop is still being retried. Never show `Stopping after this loop…` for a Loop.
   - A retry left over from one play must never stop the next one. Tie it to its play (for example a token or Event per play), not to the shared `play_active` flag.
4. **No nested console reads during a play.** While `command('ASSET PLAY …')` waits for its reply, `tick()` must not call anything that reads the console or waits for a future (`wait`, `command`, `refresh_status`). A nested read can swallow the play's terminal `ASSET OK` line, and the outer command then waits for hours. So remove the slot-status read during the play. Read the status once after the play has ended and `LV RESUME` was sent, before `busy` goes False, so Reboot unlocks with the rest of the controls. Do this after any play in which an install was started, also when the install failed, the user pressed Stop, or the clip ran out. Keep a fallback for a console failure in between.
5. **Reboot only when the panel is idle.** With items 1 and 4 the loop ends before Reboot unlocks, so remove the loop branch of `reboot_clicked` and the matching condition in `refresh_controls`.
6. **Fan controls are disabled while a video plays** (presets and slider, every kind of play), with a tooltip saying why: the board takes fan commands only between plays. The live RPM and duty keep updating. They are enabled again when the play ends.
7. **Cleanup on a lost console.** If the UART fails during a live install, `live_update`, `live_cancel` and the status flag are reset, so the next play starts clean.
8. `PANEL_VERSION = 'GUI8'`. Update `docs/demo-gui.md`: the Loop, Install/Reboot, Stop and fan rows, and the `STILL` / `longest still` text in the Frame timing tile, which is not documented yet.

Keep it small: prefer removing state to adding it. Ordinary Video, both highlights, Verify, and Install without a loop must behave as today, apart from item 3's retries and item 6.

## Tests

Extend the replay tests (`tests/test_demo_gui.py`); change the existing loop tests where they assert the old behaviour:

- A successful install during a loop ends the play without a Stop call, sends `LV RESUME`, then reads `HTTP status`, then emits `busy` False. Assert that no `HTTP status` is sent between the `ASSET PLAY` command and the end of the play.
- A failed install keeps the play running, and a second install in the same loop succeeds and ends it.
- Stop with the first answers 409, then a raised `OSError`, then 200: the play ends. Also a transient 404 in a loop.
- A stop retry from one play does not stop the next.
- Stop pressed during a live install: the install is not cancelled and the loop ends afterwards, for both a successful and a failed install.

Offscreen tests (`tests/test_demo_gui_offscreen.py`): fan controls disabled during a play and enabled after it; Install enabled again after a failed live install; Reboot disabled during a loop and enabled after it. Your sandbox may not have PySide6. Write them anyway and say clearly that they were not run; the reviewer runs them.

## Acceptance

- [ ] `scripts/check.ps1` passes (say which suites were skipped).
- [ ] No timing-dependent sleeps in tests beyond what the suite already does.

## Final message

1. Files changed. 2. How the loop end, the stop retry and the status read work now, in a few sentences. 3. Test results, and what was not run. 4. What to check on the board and the expected result. 5. Risks or things you noticed but did not change.

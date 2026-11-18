# Task A5c: I2S dies after a Wi-Fi join, and the A/V player livelocks

**Starting point:** latest commit (A5b merged: bounded acks, same-rate handle reuse, tone auto-stop, console stack fix). A5b did **not** fix the board hang. The reviewer found the real cause with the debug probe. You run alone in the main repo.

Read first: `AGENTS.md`, `docs/tasks/A5b.md`, `docs/audio.md`, `docs/chip-limits.md`, `platform/cc35xx/audio_i2s.{c,h}`, `platform/cc35xx/av_player.c`, `assets/asset_av.*`. SDK, read-only: `C:/ti/simplelink_wifi_sdk_10_20_00_39/source/ti/drivers/i2s/I2SWFF3.c`, `.../driverlib/i2s.h`, the PRCM/power driver for the I2S peripheral (`source/ti/drivers/power/PowerWFF3*`, `driverlib/prcm*` or equivalents), and the Wi-Fi bring-up path in the SDK if it touches clocks or power. doom_cc35 (read-only): `platform/cc35xx/audio_i2s.c`, `docs/audio.md` (M4.3b recovery). **No git writes, no hardware, no network, never open `secrets/`.** Never copy or rename an executable and run the copy.

## Board evidence (reviewer, 2026-11-18, A5b image)

Sequence:
1. `AUDIO TONE 1000 20000`.
2. Join Wi-Fi while the tone runs.
3. `AUDIO STATUS` gives `running=1 position=48640 underruns=38 recoveries=38 drain_timeouts=38 decode_max_us=59901`.
4. `ASSET PLAY av_sync` prints `LV OK`, then the console never returns. HTTP and ping still work.

Observations:
- **The I2S never completes a transfer again after the join.** The 20 s tone's position stops at about 48,000 samples (about 2.2 s). Every recovery ends with a busy drain (`drain_timeouts == recoveries`). Even the `av_sync` start at 44.1 kHz, which closes and reopens the handle after the 22.05 kHz tone, doesn't revive it.
- When the tone or a clip is **started after** the join, everything works: the A5 results table, 0 underruns, including under HTTP load. So the join breaks a **running** stream, and neither recovery nor a reopen repairs it.
- **Probe:** the CPU is idle (PC in `prvIdleTask`/`cc35_idle_hook`). The `lcd_console` task sits in the delayed list with a return address in `av_player_play`, at `av_player.c:63`: `if (due < 0) { vTaskDelay(pdMS_TO_TICKS(1)); continue; }`. The `audio` task waits in `ulTaskNotifyTake` inside `audio_i2s_task`.
- **Why the 5 s stall check never fires:** `audio_i2s_position()` adds an interpolated `extra` (up to one transaction) only while `running && !fault`. While fault and recovery keep toggling, the position oscillates between `completed` and `completed + extra`. The `position != last_position` test treats each change as progress, so the video loop waits for a frame that never becomes due, forever.
- The first A5 hang (tone during the join, then `ASSET PLAY`) had the same signature and was most likely the same livelock, not `I2S_close`.

## Deliverables

1. **Never livelock.** Progress detection in `av_player.c`, and anywhere else that waits on audio, must use only **confirmed completions** (`completed` advancing), never the interpolated position. Add an overall deadline: clip duration plus a margin. Fail the play with `error=` and stats when recovery keeps failing; a sensible rule is N consecutive recoveries with no completed transfer. The console must always return.
2. **Find out why a running I2S dies across the Wi-Fi join and can't be revived:**
   - Candidates:
     - the Wi-Fi bring-up switching clock sources or PLLs that the I2S audio clock (ADFS) is derived from;
     - a power-domain or peripheral reset or dependency change during the radio start;
     - the read-only current OUTPTR left non-zero by a busy drain blocking every later `startWrite`;
     - unbalanced `Power_setConstraint`/`Power_releaseConstraint(DISALLOW_SLEEP)` letting the idle hook enter a sleep state that gates the I2S clock;
     - pin re-muxing.
   - Read the SDK code to rank these.
   - Implement a **real revival path**: a full I2S peripheral reset if the PRCM/driverlib API offers one (reset, re-init, re-open), a power dependency release/re-acquire, or whatever the evidence supports. After it, a fresh `AUDIO TONE` or clip must play.
   - If no software path can revive it, document that, refuse audio with a clear error rather than hanging, and add a `docs/chip-limits.md` entry.
3. **Diagnostics:**
   - Add to `AUDIO STATUS`: the raw I2S pointer registers (current/next out), the completed count, the consecutive failed recoveries, and the power-constraint balance or I2S power/clock state if readable.
   - Add a cheap `AUDIO RESET` command if the revival path exists.
4. **Host tests:** cover the stall detector with an oscillating interpolated position and a frozen `completed`, and the consecutive-failure rule.
5. `scripts/check.ps1 -Clean`; `scripts/build-fw.ps1 -Clean` (Wi-Fi) and `-MakeVariables CC35_WIFI=0`: 0 warnings, audits pass. Update `docs/audio.md` (bug section, recovery design, new commands). Don't edit `docs/ROADMAP.md`.

## Board test for the reviewer (write exact commands and expected output)
1. Repeat the sequence above. `ASSET PLAY av_sync` must return, either playing or with a clear error, within the clip length plus a few seconds.
2. If a revival path exists, run `AUDIO RESET` (or automatic revival), then `AUDIO TONE 1000 1000`. Expect the tone heard and `position=22050 running=0`.
3. Run the four clips started after the join. Expect the A5 numbers unchanged.

## Final message format
1. Files changed. 2. Root cause with evidence (code paths, registers), ranked candidates. 3. Livelock fix and every remaining wait with its bound. 4. Revival path, or the documented limit. 5. Test results and image size. 6. Board steps with expected output. 7. Risks.

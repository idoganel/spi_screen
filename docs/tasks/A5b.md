# Task A5b: I2S stop/restart must never hang (A5 board bug)

**Starting point:** latest commit (A5 merged and board-tested; results and the bug are in `docs/audio.md` "Board results"). You run alone in the main repo.

Read first:
- `AGENTS.md`;
- `docs/audio.md`, `docs/chip-limits.md`;
- the code: `platform/cc35xx/audio_i2s.{c,h}`, `platform/cc35xx/av_player.c`, `platform/cc35xx/asset_player.c` (A/V dispatch), `firmware/cc35xx/app/main_app.c` (console task, banner);
- the SDK driver, read-only: `C:/ti/simplelink_wifi_sdk_10_20_00_39/source/ti/drivers/i2s/I2SWFF3.c` (`I2S_close`, `I2S_stopWrite`, `I2S_stopClocks`) and `source/ti/devices/cc35xx/driverlib/i2s.h` (pointer registers, the documented stop sequence near line 400);
- read-only doom_cc35 (`C:/Users/ido42/Documents/Repos/doom_cc35/`): `platform/cc35xx/audio_i2s.c` (`audio_begin_drain`, `audio_finish_drain`, `audio_init`), `docs/audio.md` (M4.3b recovery).

**No git writes, no hardware, no network, never open `secrets/`.** Never copy or rename an executable and run the copy.

## The bug (seen on the board, 2026-11-18)

1. Flash, then run `AUDIO TONE 1000 1000`. After its duration the tone keeps the I2S stream running (silence) indefinitely.
2. Join Wi-Fi while that stream runs. `AUDIO STATUS` then shows `underruns=29 recoveries=29`: the Wi-Fi join stalls I2S progress for more than 100 ms many times, and each stall runs the fault → drain → re-prime path.
3. `ASSET PLAY av_sync` (an entry with audio) prints `LV OK` and then nothing. The console task never returns. HTTP `/status` and ping still work, so the scheduler is alive and only the console task (priority 1) is stuck.

Without step 2 everything works: play after play, and tone → play, give clean stats.

The suspect is `audio_i2s_start` → `I2S_close`. The SDK's `I2S_close` spins with no timeout until `I2SGetOutPointerNext` and `I2SGetOutPointer` are both zero. The recovery drain in `audio_i2s_drain_done` handles a busy timeout by calling `I2S_stopClocks` and then `I2SSetOutPointer(0)`. That can leave a non-zero current pointer that never clears once the clocks are stopped, so the next `I2S_close` spins forever. The other unbounded waits, `xSemaphoreTake(audio.ack, portMAX_DELAY)` in `audio_i2s_stop`/`audio_i2s_start`, are also candidates. Confirm the cause by reading the code and the driverlib register semantics. If you can't prove which one it is, make all of them safe.

## Deliverables

1. **No unbounded waits in the audio lifecycle.**
   - Never enter an SDK call that can spin on the I2S pointers unless both pointers are known to be zero.
   - Pick one option and justify it:
     - (a) keep the handle open across plays and only reopen when the rate changes, after a bounded drain;
     - (b) your own bounded close: a bounded wait for the pointers, then a peripheral reset or reinitialisation that really clears them (check the driverlib/PRCM APIs for an I2S reset), then the SDK close;
     - (c) something equivalent.
   - Every semaphore wait in start/stop gets a timeout. On timeout, print a clear `AUDIO ERROR ...` line, count it in `AUDIO STATUS`, and make the A/V play return an error instead of hanging.
   - After any failure, a later `AUDIO TONE` or `ASSET PLAY` must work again without a reset, or fail cleanly with an error line.
2. **`AUDIO TONE` stops itself** at the end of its duration: the stream stops and `running=0`. It must not run silence forever. `AUDIO STOP` still works mid-tone.
3. **Wi-Fi join stalls:**
   - Find out why the audio task (priority 2) makes no progress for more than 100 ms during the Wi-Fi join: the SDK/Wi-Fi task priorities, interrupt masking, or blocking calls. List the Wi-Fi/SDK task priorities you find.
   - If a safe fix exists, apply it, for example an audio task priority above the Wi-Fi bring-up work without starving the HIF, or a progress timeout matched to the real stall. Otherwise document the limitation: audio during a Wi-Fi join may glitch, but must recover and never hang.
   - Add an entry to `docs/chip-limits.md` if the cause is an SDK or silicon limit.
4. **Console stack:**
   - The minimum free console stack after A/V playback is 800 of 4096 B. Move the large stack buffers in the A/V stats path (the 640-byte `text` buffer in `av_player.c`, and others you find) out of the console stack, or raise the stack size.
   - Report the new minimum as measured by the existing `MEM` output (expected value only; the reviewer measures it).
5. **Boot banner:** it still says `SPI SCREEN A3`. Make it print a meaningful build tag that doesn't need editing on every task, such as the git hash it already prints, and drop the stale task ID.
6. **Tests and docs:**
   - Host tests for whatever lifecycle or state logic you can extract (for example a state machine for start/stop/drain/recover with fake pointer registers that never clear).
   - `scripts/check.ps1 -Clean`; `scripts/build-fw.ps1 -Clean` (Wi-Fi) and `-MakeVariables CC35_WIFI=0`, with 0 warnings and passing audits.
   - Update `docs/audio.md`: the I2S section, the commands, and the bug note under "Board results", which should point to the fix. Don't edit `docs/ROADMAP.md`.

## Board test for the reviewer (write exact commands and expected output)

1. `AUDIO TONE 1000 1000`, then `AUDIO STATUS` after 2 s. Expect `running=0`.
2. Run `AUDIO TONE 1000 20000`, and join Wi-Fi with `tools/wifi.py` while it plays. Then run `AUDIO STATUS` and `ASSET PLAY av_sync`. Expect stats and no hang, whatever the recovery count.
3. Run the four A/V clips again. Expect the same numbers as the A5 results table (0 underruns, offset within one frame).
4. `MEM` after the plays: the console stack margin.

## Final message format
1. Files changed.
2. Root cause (with the evidence from code and registers), the chosen lifecycle design, and every remaining wait with its bound.
3. Wi-Fi stall findings (task priorities, cause, fix or limitation).
4. Test results; image size and RAM deltas.
5. Board test steps with expected output.
6. Risks.

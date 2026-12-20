# CPU1 board handoff: measure where the demo's CPU goes (no code changes)

For the agent on the demo PC. Board #2X is attached here. This session **only measures**: no source or firmware changes, no flashing, no update installs. The numbers decide which CPU1 fixes get built next.

Read first: `AGENTS.md`, [CPU1 spec](CPU1.md), [cpu-audit.md](../cpu-audit.md) (the findings C1–C13 referred to below), and `docs/demo-qa.md` §1 (how `SYS CPU` is computed).

## 0. Setup and checks

1. **Close the demo panel** (`tools/demo_gui`). It holds the serial port and requests telemetry, which skews the windows.
2. **Find the port:** `python -c "import serial.tools.list_ports as l; [print(p.device, p.description, p.serial_number) for p in l.comports()]"`. Use the **XDS110 Application/User UART** whose serial is `LS420DOM` (#2X). A different serial means a different LaunchPad: stop and ask the owner. The examples below use `COM25`; substitute the real port.
3. `python -B tools/console.py COM25 0.5 "BENCH INFO" "ASSET LIST" "WIFI STATUS" "LED STATUS" "FAN STATUS"`
   - Expect version `0.6.0.7` (build `1630064`). Firmware since then changed nothing on the board, so do **not** flash. If the version differs, write it down and carry on. Results are only comparable within one version.
   - `ASSET LIST`: PSRAM does not survive a power cycle. If `v_real` / `v_real_audio` are missing, upload the demo pack over Wi-Fi in step 4.
   - `WIFI STATUS`: note the IP. If not joined, join with `tools/wifi.py` and this PC's credentials file. Never print or quote the credentials.
4. Pack (only if missing): `python -B tools/packpush.py <ip> build/demo-real-av.bin`, about 10 s. This PC's copy may sit elsewhere. It is the `v_real` A/V pack the panel uses.
5. Update file for verify-only runs: any `build/mb16/update-*.siv` signed with the demo key (for example `update-0.4.0.0.siv`). Verify does not check the version and writes nothing. Never pass `--install` in part 1. The only install is the CPU2 image in part 2.

All runs use `tools/cpu_bench.py`. Each run opens a fresh `SYS RESET` window, does one thing and reads `SYS CPU` the moment it ends. **Run each measurement 3 times** and keep all raw output: the rows that start with `SYS CPU`, `LV `, `ASSET`, `AUDIO`, `LED` and `FAN`. "Busy" below means `100 − idle_pct`. Also record the per-task `pct` for `lvgl`, `lcd_console`, `audio`, `http`, `led` and `IDLE`.

The board's fan really spins during `--fan` runs. The script sets it back to 0 at the end.

## 1. Idle fan screen (C1, C9, C12): most important, do first

```powershell
python -B tools/cpu_bench.py COM25 idle --seconds 20                 # A: fan stopped
python -B tools/cpu_bench.py COM25 idle --seconds 20 --fan 60        # B: fan turning, icon spinning
python -B tools/cpu_bench.py COM25 idle --seconds 20 --fan 60 --lv pause   # C: same, LVGL paused
```

- In B, `FAN STATUS` must show a steady non-zero RPM, and `LV STATS` many frames (about 59/s expected). If the RPM stays 0 (no tach), rerun B and C with `--demo off`, which turns the icon from the duty alone, and say so in the results.
- **C1 is worth building if `lvgl` pct in B minus A is 5 points or more.** C − A isolates the fan-control cost from drawing.
- A's `lcd_console` pct is the console polling floor (C9: worth it if ≥ 0.5).
- Also run B once with `--fan 100` to see whether the cost scales with the icon speed.

## 2. Video (C4, C5, C10, C11)

```powershell
python -B tools/cpu_bench.py COM25 play                       # D: v_real x2, audio, LEDs AUTO (the demo case)
python -B tools/cpu_bench.py COM25 play --noaudio             # E: same clip, no audio (C4 spin)
python -B tools/cpu_bench.py COM25 play --led off             # F: LEDs off, edge sampling still runs (C11)
python -B tools/cpu_bench.py COM25 idle --seconds 20 --lv pause   # G: right after D, audio task stopped (C10)
```

- Every play must show 300 frames, 0 late or dropped frames, 0 underruns and 0 I2S errors. Otherwise discard the run and note it.
- From D, record `audio` pct and the `ASSET AV` fields (`audio_decode_us_per_video_frame` if printed, `min_ring`, the offsets). **C5 is worth building if `audio` is 3 points or more.** The audit estimates about 5.8.
- **E − D (`lcd_console` pct):** audio paces D and the spin paces E, so compare their `lcd_console` µs per frame. The audit expects E to be 3–5 points higher than it needs to be.
- **G vs A:** the `audio` row should be about 0 in A (task not yet created after boot, if A was first) and shows the C10 cost in G. Expect 0.2–0.7.

## 3. Video plus update verify (C3, C7, C8): the 70% case

```powershell
python -B tools/cpu_bench.py COM25 play --verify <ip> build/mb16/update-0.4.0.0.siv   # H
python -B tools/cpu_bench.py COM25 play --verify <ip> build/mb16/update-0.4.0.0.siv --led off  # optional
```

- The `verify` line must end with `ok=true`, at about 220–250 KB/s. Record `http` pct, the `kb_s`, `chunks` and `ms_crypto` fields from the verify line, and busy.
- **H − D busy** is the update cost. Earlier runs on 0.6.0.7 gave about 70% busy for H. Expect `http` to hold most of the difference.
- For a cleaner per-chunk figure, also run the verify with the board idle (LVGL paused, nothing playing): `python -B tools/console.py COM25 0.3 "LV PAUSE" "SYS RESET"`, then `python -B tools/siv_push.py <ip> <siv> --verify --rate 250`, then `python -B tools/console.py COM25 0.3 "SYS CPU" "LV RESUME"`. That window includes a few seconds of console waits, so use `http` `runtime_us / chunks`, not busy.

## 4. Pack upload (C2)

```powershell
python -B tools/cpu_bench.py COM25 upload <ip> build/demo-real-av.bin    # I
```

- Record `http` pct, `crc_ms`, `finish_ms` and the upload rate from the `upload` line. The audit puts the double CRC at 6–10 points during the upload, out of the `http` row. **`crc_ms` ÷ upload seconds** is the share of the upload spent on CRC.
- This replaces the PSRAM pack with the same file, so `v_real` stays playable.

## 5. Results

Add a section **"Board results, <date>"** at the end of `docs/cpu-audit.md`:

| Run | Busy % (3 runs) | lvgl | lcd_console | audio | http | led | Notes (fps, RPM, late/underruns, kb_s, crc_ms) |
|---|---|---|---|---|---|---|---|
| A idle, fan stopped | | | | | | | |
| B idle, fan 60 | | | | | | | |
| B' idle, fan 100 | | | | | | | |
| C B with LVGL paused | | | | | | | |
| D A/V play | | | | | | | |
| E no-audio play | | | | | | | |
| F A/V, LEDs off | | | | | | | |
| G idle after play | | | | | | | |
| H A/V + verify | | | | | | | |
| I pack upload | | | | | | | |

Then give one line per finding, C1–C11: **build / skip / unclear**, with the number that decided it, using the thresholds above. Last, give a ranked list of the fixes to build, by measured points saved in the demo scenarios (D and H matter most, then the idle screen).

Paste the raw output into `build/cpu1-board/` (git-ignored), not into the doc. Don't commit unless the owner asks. Leave the board as found: `LV RESUME`, `LED AUTO`, `FAN 0`, the demo pack loaded.

## Part 2: the CPU2 fixes (branch `codex/CPU2`)

Do this only after part 1 is complete on 0.6.0.7: its table is the baseline. Branch `codex/CPU2` has one commit per group, G1–G7. [CPU2.md](CPU2.md) describes them. The branch's own "CPU2 implementation" notes are not needed for measuring. Each group mainly moves one of the part 1 runs, so one image with all groups is enough:

| Group | Finding | Run that shows it | Merge if |
|---|---|---|---|
| G1 fan backdrop | C1 | B, B′ (`lvgl` pct) | B − A `lvgl` drops clearly; no arc artefacts under the icon at several duties, with the knob focused and unfocused |
| G2 silent sleep, LED sampling | C4, C11 | E, F (`lcd_console`) | E and F drop; a 20-loop silent play (`play --noaudio --loops 20`) still takes ~100 s with 0 late |
| G3 PCM span copy | C5 | D (`audio` pct, `audio_decode_us_per_video_frame`) | `audio` drops; sound, offsets and `min_ring` unchanged |
| G4 audio worker parks | C10 | G (`audio` pct) | G's `audio` row ≈ 0; 5 quick play/stop/play cycles all start and finish |
| G5 SIV header reuse | C3, C7, C8 | H, idle verify (`http` `runtime_us / chunks`) | per-chunk `http` time drops at the same `kb_s`; both tampered files still fail (`reason=tag`), then the good file passes |
| G6 single CRC pass | C2 | I (`http` pct, `crc_ms`) | `crc_ms` roughly halves; the pack is valid and plays |
| G7 console back-off | C9 | A (`lcd_console`) | A's `lcd_console` drops; console replies stay prompt; one serial load still works (below) |

"Drops clearly" means by more than the spread of the three runs. Every play still needs 300 frames with 0 late, dropped, underruns and I2S errors.

### Install 0.6.1.0 (CPU2 merged)

The owner merged `codex/CPU2` into master before this run (`2493825`), so the image to measure is master, built by the reviewer as **0.6.1.0**. The demo PC can't build firmware or host C (no Windows SDK, no TI Clang 4.0.4 LTS). Don't install either and don't switch compiler, and don't build images there. The owner copies the update file across.

The board is in trial on **0.6.0.9**, the image the demo PC built from the uncommitted `zip-import` tree with TI Clang 4.0.2. Don't accept it. Reject it first: `python -B tools/siv_push.py <ip> --reject`, then `python -B tools/siv_push.py <ip> --reboot`. Wait for Wi-Fi, then `BENCH INFO` must show `0.6.0.7` again.

1. Before anything else, put the repo back on `origin/master`. Its tools and docs are what this handoff uses. Branch `zip-import` was a merge of a GitHub zip of `origin/master` into the older local `5c94e8f`. `origin/master` already holds everything from `5c94e8f` (imported as GUI8 in `af167c9`, then fixed), so drop that branch. Its own `docs/cpu-audit.md` table is already copied into master. `build/` is git-ignored, so `build/cpu1-board/` survives:
   ```
   git checkout -f master
   git fetch origin
   git branch backup/demo-pc-2026-12-15 5c94e8f
   git reset --hard origin/master
   git branch -D zip-import
   git log --oneline -1          # the commit that added this paragraph or newer
   ```
2. Put the supplied file at `build/mb16/update-0.6.1.0.siv` and check it. Expect 1,773,792 B and SHA-256 `ca9f79794aad32ad1c9eb09ca0f843b756dd336aafd627fe2e07c8b55ce2d266`. Check with `python -c "import hashlib,sys;print(hashlib.sha256(open(sys.argv[1],'rb').read()).hexdigest())" build/mb16/update-0.6.1.0.siv`. If it doesn't match, stop. The board checks the SIV tag anyway, but a wrong file wastes an install.
3. Remove the old `build/mb16/update-0.6.0.8.siv` if it was copied earlier. It holds the same code, but don't install it: 0.6.1.0 is the version that matches master.
4. Install **over Wi-Fi, not with the programmer**. After an earlier Wi-Fi install the board may boot slot 2, and a programmer flash to slot 1 would not take. Run `tools/siv_push.py` from the repo that has the file:
   - `python -B tools/siv_push.py <ip> build/mb16/update-0.6.1.0.siv --install --rate 250`. Expect `staged=true`. The erase takes about 7.5 s before data flows.
   - `python -B tools/siv_push.py <ip> --reboot`, wait for the board to rejoin Wi-Fi (`WIFI STATUS`), then `python -B tools/siv_push.py <ip> --accept` and `python -B tools/siv_push.py <ip> --reboot` again.
   - `BENCH INFO` must show `0.6.1.0`. The pack in PSRAM is lost on reboot only if power drops. Check `ASSET LIST` and re-upload if needed.
5. Rerun A–I exactly as in part 1, 3 times each, plus the extra checks in the table. G7's serial-load check: `python -B tools/packload.py <port> build/demo-real-av.bin --dest psram`. Expect `ASSET DONE 0`, `naks=0`, `psram_valid=1`. It takes about 100 s.

### Results for part 2

Add a second table, **"CPU2 on board, <date>"**, under the part 1 table in `docs/cpu-audit.md`: the same rows, with a "Δ vs 0.6.0.7" column per row. Then give one line per group, G1–G7: **merge / drop / unclear**, with the deciding numbers. The groups are already merged, so a **drop** verdict means the reviewer reverts that group's commit on master. Don't change code or commit.

The board stays on 0.6.1.0 afterwards, accepted. That's fine for the demo, since every group passed the host tests. A reverted group ships in a later 0.6.1.x, because install refuses downgrades.

## If something goes wrong

- The console doesn't answer: a clip may still be playing. Wait 20 s, or stop it over Wi-Fi with `python -B tools/packpush.py <ip> --stop`.
- A verify ends with `reason=...` on the good file: rerun it once. If it fails again, stop and report the full line.
- `Access is denied` from any command: report it and don't retry variants (`AGENTS.md` rule 9).

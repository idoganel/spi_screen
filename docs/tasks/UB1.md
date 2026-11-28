# Task UB1: Console UART at 3 Mbaud by default

**Starting point:** latest commit. Read first: `AGENTS.md`, `platform/cc35xx/bringup.{c,h}` (`cc35_console_init`, `cc35_console_reopen`), `platform/cc35xx/asset_player.c` (the runtime baud switch used by `ASSET LOAD`), `firmware/cc35xx/app/main_app.c` (boot banner `UART1=115200`), `firmware/cc35xx/makefile`, every PC tool that opens the console (`grep -rln 115200 tools/`: `console.py`, `benchrun.py`, `bench_ab.py`, `wifi.py`, `packload.py`, `perfrun.py`, `siv_send.py`, `hsmi2s.py`, `tools/demo_gui/workers.py`), `docs/firmware.md`, and doom_cc35 `docs/benchmarks.md` and `ROADMAP.md` M1.3 (read-only: 4 Mbaud measured error-free board-to-PC over the XDS110; PC-to-board capped near 131 KB/s by the XDS110).

## Why

The owner runs the XDS110 back-channel at 3-4 Mbaud on this board as their own default ("very reliable"). At 115200 one `SYS LOG` line holds the UART and the console mutex for about 29 ms. That made no measurable difference to video on 2026-11-28 (same gap stats with and without the 2 Hz stream), but replies and telemetry are slow, and the PC panel wants faster updates.

## Deliverables

1. **Firmware:**
   - The console opens at `CC35_CONSOLE_BAUD`: a makefile variable, default `3000000`. Keep `115200` selectable.
   - The boot banner prints the real rate.
   - `ASSET LOAD`'s temporary high-speed switch still works. When the console already runs at or above the load rate, it doesn't switch.
   - The lite image follows the same variable.
   - Before choosing the default, check from the TRM or SDK UART2 driver that the UART clock divides to 3 Mbaud within tolerance, and state the actual baud error. If 3M is worse than 4M, say so and pick the better one.
2. **PC tools:**
   - Add one shared default, for example `tools/serial_config.py` with `BAUD = 3000000`, overridable by an environment variable `CC35_BAUD` and by a `--baud` option where a tool already has options. Every tool that opens the console uses it.
   - `console.py` keeps its positional interface.
   - `packload.py`'s high-speed switch must cope with the faster base rate.
   - The PC panel uses the shared default, and also takes a `baud` field in its settings file.
3. **Auto-detect (small):**
   - When `console.py`, `benchrun.Board` and the panel open the port and get no valid prompt or reply, they retry once at 115200 and say which rate answered.
   - This covers a board still running an older image. Don't spread it into every tool: use one helper.
4. **Docs:**
   - `docs/firmware.md`: the rate and how to change it.
   - The README or `docs/build-here.md` line that mentions 115200.
   - `AGENTS.md` mentions the console rate only if it already does.

## Boundaries

No git writes, no hardware, COM ports, flashing or network. Never open `secrets/`. `third_party/`, doom_cc35 and `C:/ti` are read-only. AGENTS rule 9. Run one build at a time. Another task (O1c) edits `main_app.c` (`BENCH INFO`), the makefile flash settings and the flash scripts in parallel. Keep your edits there minimal (the banner line and one makefile variable block) so they merge cleanly. Don't edit `docs/ROADMAP.md` or the plan files at the repo root.

## Acceptance criteria

- [ ] `scripts/check.ps1` passes, with the tool tests updated for the new default
- [ ] Signed builds with 0 project warnings: the default product passes its audit. Its size grows by at most a few bytes; it has 224 B of headroom, so report the delta. The demo preset `CC35_DEMO=1` is built last. Lite B is unchanged in size or the delta is explained.

## Final message format

1. Files changed
2. Baud choice with the divider and error arithmetic
3. Sizes
4. Commands run with results
5. Board steps: flash, then `python -B tools/console.py COM17 1 "BENCH INFO"` at the new default; the 115200 fallback against an old image
6. Risks

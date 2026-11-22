# X2 board test handoff (2026-11-22)

For the agent running the X2 hardware test, possibly on a PC without Wi-Fi. Read `AGENTS.md` first;
its rules apply. Exception for this handoff: you **may** open the board's COM port, and you may flash
only as described in step 0. No git writes unless the owner asks.

## Where things stand

- X2 is committed (`8bb2de5`), spec `docs/tasks/X2.md`. Offline checks pass: `check.ps1`, both firmware
  variants with 0 warnings, `fw_audit`. **Nothing has run on the board yet.**
- The board procedure, with expected output for every step, is **`docs/firmware.md` § "X2 board
  procedure"**. Follow it step by step. This file only adds setup and the reporting rules.
- Hardware: same as X1 (`docs/x1-board-results.md`). LP-EM-CC35X1ET **with PSRAM**, W25Q12PWSSIM on SPI0.
  Find the console with the port listing in `docs/tasks/X1-board-handoff.md`; it was COM8 on the test PC.
- Console tool: `python -B tools/console.py <COMx> <idle_s> "" "CMD" ...` (see the X1 handoff for
  idle times). **Close it before running `tools/packload.py`**: both open the same port.

## Step 0: the board needs the X2 image

The board currently runs X1. The banner must show an X2 build: `ASSET LIST` prints `ring_bytes=1048576`
and `capacity=7008192`. If it doesn't, you have two ways to get the image on:

- **A (simplest):** the owner flashes on the main PC (`scripts/build-fw.ps1`, then `scripts/flash.ps1`),
  then moves the board back.
- **B:** on this PC, if the TI toolchain from `AGENTS.md` is installed:
  `powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1`, then
  `powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -Serial <XDS110 serial>`.
  Without the toolchain, stop and ask for option A. Don't copy `build/fw` from another PC: its toolbox
  settings hold that PC's absolute paths.

## The test packs

`build/` isn't in git. Two ways to get the packs:

- Copy `build/x2_m15.bin` (11,716,034 B), `build/x2_m20.bin` (11,260,004 B) and `build/x2_m30.bin`
  (10,625,664 B) from the main PC into `build/` here. Check the sizes match.
- Or rebuild them with the commands in `docs/tasks/X2.md` § "Test content". That needs ffmpeg and the
  host `assetpack.exe` from `check.ps1`.

Each UART upload at 1 Mbaud takes about 3-4 minutes. The store holds **one pack at a time**, so upload
m15, test it, then upload m20, and so on.

## Also close X1's open item (2 minutes, before X2 step 2)

This step erases the start of the flash, so run it **before** uploading a pack:

`XF TEST 0 65536 2` (a different pattern) → `errors=0`, then `XF ERASE 0 64k`, then `XF READ 0 32` →
all `ff`. Record it in `docs/x1-board-results.md`.

## Rules for this run

- Don't fix bugs. For each failure record the command, the full output and your diagnosis; fixes become
  task `X2b`.
- For step 4, the result that matters: m15 and m20 at target fps with `late=0 underruns=0`, and the panel
  free of stale bands or corruption (ask the owner to watch). m30 is a measurement, not pass/fail.
- If an upload fails at 2, 3 or 4 Mbaud, record it and go back to 1 Mbaud.
- Save the console logs under `build/x2-board/`. Write the results to **`docs/x2-board-results.md`** in
  the format of `docs/x1-board-results.md` (setup, verdict, a table per step, raw logs in an appendix).
- Update the `docs/ROADMAP.md` X2 row and add a short "Board results" subsection to `docs/firmware.md`
  § X2, only if the owner will commit from this PC. Otherwise just hand back `docs/x2-board-results.md`.
- Don't start X2w, X3 or anything else.

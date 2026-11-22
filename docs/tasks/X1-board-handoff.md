# X1 board test handoff (2026-11-22)

For the agent running the X1 hardware test on another PC. Read `AGENTS.md` first. Its rules still
apply, with one exception for this handoff: you **may** open the board's COM port, because the board
test is the task. Still no flashing unless step 0 says so, and no git writes unless the owner asks.

## Where things stand

- X1 code is committed (`6caf899`), plus doc commits `c061b8e` and `c1ab185`. Spec: `docs/tasks/X1.md`.
  Driver docs: `docs/firmware.md` § X1. Wiring and datasheet facts: `docs/hardware.md` § External flash.
- **The board already runs the X1 image.** Its boot banner reads
  `SPI SCREEN build=5be850b Nov 22 2026 02:17:44 board=#2X ET PSRAM=1 ...`. The build string shows the
  parent commit because the image was built from the working tree before X1 was committed. The code is
  identical to `6caf899`.
- The no-chip check passed on this board on 2026-11-22:
  - `XF PROBE present=0 jedec=000000`, and `XF INFO` gives `error=absent`
  - `LCD DMA SLOTS first=0 second=5`
  - fan scene 61.1 fps with `errors=0`
  - `ASSET PLAY v_motion 5`: 29.999 fps, `late=0`
  - 0 LCD timeouts
- The owner has since soldered a **Winbond W25Q12PWSSIM** (1.8 V, 16 MiB, SOIC-8) to SPI0, using the
  table in `docs/hardware.md`.
- **Not tested yet:** everything with the chip fitted (steps 1-6 below).

## Hardware and port

- Use the LP-EM-CC35X1ET board **with PSRAM**. The banner must say `PSRAM=1`. The board without PSRAM
  prints nothing on current images, so don't debug that one.
- Find the console port with
  `python -c "import serial.tools.list_ports as l; [print(p.device, p.description, p.serial_number) for p in l.comports()]"`.
  It's the XDS110 port named **"Application/User UART"**, not "Auxiliary Data Port". The baud rate is
  115200, already set in `tools/console.py`.
- Before the first boot with the chip, ask the owner to confirm two things: VCC at the chip (SOIC-8
  pin 8) measures about 1.8 V and never 3.3 V, and pins 3 (/WP) and 7 (/HOLD) are pulled to 1.8 V
  through 10 k. Both are live inputs on the "M" part (QE=0); a floating pin gives random failures.

## Console tool

```
python -B tools/console.py <COMx> <idle_s> "" "CMD1" "CMD2" ...
```

- `""` drains whatever the board has already printed.
- `idle_s` is how long the port must stay quiet before the next command is sent. Use 3-4 s for normal
  commands. Use more than the run time for commands that stay silent while they run (`LV BENCH 5`
  needs 8 s; a long `XF TEST` at 1 MHz needs about 10 s).
- After `SYS RESET`, use `idle_s` 6 or more to catch the whole boot log.
- An unknown `LCD ...` command pauses LVGL (`LV paused for LCD`). Send `LV RESUME` afterwards.

## Step 0: confirm the image (no flashing expected)

`SYS RESET` and read the banner. If it isn't the X1 image (no `XF PROBE` line at boot), rebuild and
flash:

- `powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1`, then
  `powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -Serial <XDS110 serial>`.
- The default serial is `LS4205DO`; take this PC's value from the port listing.
- This needs the TI toolchain at the `AGENTS.md` paths. If the PC doesn't have it, stop and tell the
  owner.

## Board plan with the W25Q12PWSSIM fitted

Save the console output of every step under `build/x1-board/` (git-ignored).

| Step | Commands | Pass |
|---|---|---|
| 1 Probe | `SYS RESET` (idle 6), then `XF INFO`, `XF SFDP`, `XF STATUS` | Boot line `XF PROBE present=1 jedec=ef8018 bytes=16777216 ...`. `XF INFO`: `limited=0`, `sfdp=1`, DMA 4/5. The name prints as `W25Q128JW`; that's expected, since the W25Q12PW-IM shares ID `EF8018` and the name is cosmetic. SFDP signature `53464450`. If you see `jedec=000000` or `ffffff`, stop: it's wiring or power. Report it to the owner and don't change code. |
| 2 Data, 1 MHz | `XF CLK 1000000`, `XF TEST 0 65536` (idle 10), `XF STATUS`, `XF READ 0 256` | `XF TEST ok len=65536 ... errors=0`. `XF STATUS` shows no failed/retries/timeouts. |
| 3 Data, faster | Repeat step 2 at `XF CLK 10000000`, `20000000` and `40000000` | Same as step 2. Record the clock that `XF CLK` actually reports. If a speed fails, record the highest clean one and keep going at that speed. |
| 4 Guards | `XF ERASE 1 4k`, `XF READ 16777216 1` | Both refused (alignment, range). |
| 5 Read speed | `XF CLK 20000000`, `XF BENCH 1048576 4`; wait for the final `XF BENCH len=...` line. Then the same at 40 MHz. | Nonzero `dtcm_kbs`/`psram_kbs`, `jobs=4096 retries=0 failed=0`. |
| 6 Separate bus | Playback alone first: `ASSET PLAY v_motion 30`, `LCD DMA STATUS`, `LCD TIMEOUTS`. Then **in one `console.py` call**: `XF BENCH 1048576 8`, then `ASSET PLAY v_motion 30` straight after, then `LCD DMA STATUS`, `LCD TIMEOUTS`, `XF STATUS`. | The bench runs as a background task, so its final line must print **during** playback. Expect `jobs=8192 retries=0 failed=0`. Playback stays at about 30 fps with `late=0` and the same `spi_wait_us/frame` as playback alone (about 12.3 ms/frame on 2026-11-22). No new LCD timeouts; `LCD DMA SLOTS first=0 second=5`. Record the idle and concurrent flash kB/s. |
| 7 Radio load | Join Wi-Fi (below), then repeat step 6 while `python -B tools/udpblast.py <board IP> 120 1000` runs in a second shell. Add `WIFI STATS`. | No LCD timeouts. Flash `retries` bounded and `failed` (terminal) 0. Video `late` about the same as step 6. |

The `av_motion` clip named in older docs isn't in the pack on this board (`ASSET LIST` shows
`v_motion`, `v_sparse`, `a_icon`, `i_logo`). Use `v_motion`; 30 loops is about 6 s.

**Wi-Fi for step 7:** `python -B tools/wifi.py --port <COMx> --credentials secrets/wifi.json join`,
then `status` for the IP. Never print or log the password. Only the tool reads that file; don't open
`secrets/` yourself. If this PC has no `secrets/wifi.json`, skip step 7 and say so.

## What to record when done

1. The `docs/ROADMAP.md` X1 row:
   - all steps pass: mark it **done** with the date and key numbers (ID, highest clean clock, bench
     kB/s idle and during playback, video late/fps during the bench);
   - otherwise: what failed.
2. A short "Board results (2026-11-xx)" subsection in `docs/firmware.md` § X1, with the measured lines.
3. Any new silicon/SDK limit → `docs/chip-limits.md`. Any new SDK workaround →
   `docs/software-limitations.md` (AGENTS.md rules 10-11).
4. Don't fix driver bugs in this run. Write down the failing command, its output and your diagnosis
   for the owner; a fix becomes task `X1b`.
5. Don't start X2 (pack store on external flash) or Q1.

## Later: the second part (W25Q256JWFIM)

- SOIC-16 with a different pinout: the second column of the table in `docs/hardware.md`.
- ID `EF8019`. It powers up in 3-byte mode, so X1 uses the first 16 MiB and shows `limited=1`.
- Run the same plan, and expect `bytes=16777216 limited=1`.

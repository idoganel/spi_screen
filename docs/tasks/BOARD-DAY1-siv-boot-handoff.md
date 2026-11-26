# Handoff: SIV demo does not boot on board #2X

Written 2026-11-26 at the end of board day 1. Full results of the day: `docs/board-day1-results.md`. Original plan: `docs/tasks/BOARD-DAY1-handoff.md`. The SIV procedure itself: `docs/tasks/SIV2-board-handoff.md`.

## The task

Find out why the SIV demo image (`firmware/siv_demo`, built by `scripts/build-siv.ps1`) prints nothing after flashing, and fix it. Then run the SIV2 board handoff: `SIV KAT`, `SIV BENCH`, verify, install, trial, rollback, negative cases, and last the fuse-comparing `SIV ACCEPT`. The SIV demo has **never run on any board** (`docs/siv-ota.md`: every board check is "board pending"). This is the first attempt, so a bug in the new code is the most likely explanation, not a problem with this PC.

## Setup on this PC

- Repo: `C:\dyson\spi_screen` (no spaces, copied from OneDrive). Board #2X (LP-EM-CC35X1ET), XDS110 serial `LS4205DO`.
- Console is **COM8** (115200 8N1), not COM17 as the older docs say. COM9 is the XDS110 auxiliary port.
- Python: `C:\python3` must come first on PATH (the `python` on PATH is 2.7). `py -3` works. `cryptography` and `pyserial` are installed.
- TI tools here: `C:/ti/ccs2110/...` (not ccs2100), `C:/ti/ti-cgt-armllvm_release` (not `ti_cgt_arm_llvm_4.0.4.LTS`), SDK 10.20.00.39, SysConfig 1.28.0, Toolbox 4.3.23.
- Console helper: `py -3 -I build/cons.py COM8 <idle_s> <limit_s> "CMD1" "CMD2" ...` prints each reply. `tools/console.py` hung once when the port never went quiet, so prefer this one with a limit. Close any other terminal on COM8 first.
- **Build SIV** (about a few minutes per version; all three built fine, 0 warnings in our files):

  ```powershell
  $env:PATH = 'C:\python3;' + $env:PATH
  $env:GMAKE = 'C:/ti/ccs2110/ccs/utils/bin/gmake.exe'
  $env:TICLANG_ARMCOMPILER = 'C:/ti/ti-cgt-armllvm_release'
  powershell -ExecutionPolicy Bypass -File scripts/build-siv.ps1 -Version 1.0.0.0
  ```

- **Flash SIV:** `scripts/flash-siv.ps1 -Version 1.0.0.0` with `C:\python3` first on PATH (else `audit_build.py` dies with a Python 2.7 syntax error). Its generated settings already use absolute paths.
- **Flash the product image (restore):** `scripts/flash.ps1 -Serial LS4205DO`. Before it, `build/fw/toolbox/tool_settings.json` must hold absolute paths (`C:/dyson/spi_screen/build/fw/toolbox/...`), otherwise the Toolbox says "programming_instructions ... couldn't be found". `build-fw.ps1` regenerates that file with relative paths, so patch it with `sed -i 's#"build/fw/toolbox/#"C:/dyson/spi_screen/build/fw/toolbox/#'` after any build. A flash hung once while loading the wireless image; killing `simplelink-wifi-toolbox.exe` and retrying worked.
- `build/fw` currently holds the known-good **product image** (signed 1,735,772 B, demo glue). A copy of it is in `build/fw-product-backup/` (`toolbox/`, `spi_screen.out`, `spi_screen.map`). Any firmware build into `build/fw` overwrites it; copy `toolbox/*.*` back (not `-r`; the `temp` subfolder breaks `cp`).

## State of the board right now

- Product image running (restored after the SIV attempt). Fan sweep demo visible; `LV SCENE app` switches to the watch/fan/video demo (a reset returns to the fan scene).
- Wi-Fi: joined the open network `Stab_WPA3` earlier (credentials file `build/wifi-temp.json`, `tools/wifi.py ... join`); a reset drops the join. The PC must be connected to the same network to reach the board. The demo pack `build/demo/demo_1p3mb.bin` is loaded in PSRAM only (not saved).
- Flashing this board does not need the owner's permission. Physical actions (reset, replug, wiring) do. The SIV flash map erases the asset pack and saved Wi-Fi settings; the product image restores the normal map.

## What the SIV demo does and does not do (facts)

- Flashed 1.0.0.0 (78,988 B signed image): the Toolbox log is clean, rc=0.
- Console: **0 bytes on COM8 and COM9** after flash, after resets (several), after a USB power cycle, and a 90 s listen. The code prints `SIV BOOT version=... build=...` right after `UART2_open` in `siv_app_task` (`firmware/siv_demo/app/siv_app.c`, around line 233), so the app task does not reach that point, or the UART does not work.
- `flash-siv.ps1 -Debug` fails: `Timeout occur while waiting for acknowledge from device before move to execution`. The same `-Debug` flash of the **product** image succeeds. The unsigned debug action requests of both images are byte-identical (`cmp`).

## Ruled out (compared with the working product image)

- UART pins (5, 6) and DMA channels (2, 3): identical in both syscfgs.
- Linker: same vector placement (`.resetVecs` at 0x14002000 behind `.reserved` 0x2000), entry point `resetISR`.
- `cc35xx-conf.bin` and `primary_tbl_image.bin`: byte-identical.
- Programming reports: identical.
- Tools and paths: builds are clean, flash writes all images.

## Differences found, not yet explained (start here)

1. **The demo is the only image built with `memory.ota = true`** (`siv_demo.syscfg`; the product has `ota = false`, `vendor_specific_max_size_kb = 1280`). The demo's `FLASH_SIZE` is 0x111000, against 0x2FB000 for the product.
2. `boot_sector_image.bin` **differs** between the demo and the product build. This may be expected for another flash map, but I did not verify it.
3. `programming_instructions_image.sign.bin` differs (also plausible for another map, unverified).
4. The demo adds `AESCTR`, `AESCMAC` and `HSM` modules (`usePsramWithCrypto = false`, `useFlashWithCrypto = false`) and a `siv_psram` NOINIT section; `main()` only calls `Board_init()` and starts a 3072-word `siv` task with FreeRTOS heap 32768. The product uses heap 16384 and a different task set. I did not review `Board_init`, the FWU/`psa_fwu` init, or `siv_hsm_open` for something that blocks before `UART2_open`.
5. The demo's DRAM use is 0x22988 of 0x7f250 and PSRAM use is 0x4000, so it is not a RAM overflow.

## Suggested approach

1. **Bisect with a trivial image.** Build the smallest possible variant of the demo (same syscfg incl. `ota = true`, but `main` that opens the UART and prints one line, no HSM/FWU). If that prints, the bug is in the app or HSM init; if it does not, the OTA flash map or boot sector setup is the problem. This needs only builds and flashes, which are allowed.
2. Read what runs before `UART2_open`: `Board_init`, static constructors, anything the HSM/AES modules do at startup, and the FreeRTOS config in the generated `syscfg` (`ti_freertos_config.c`, 32768 heap and 3072-word task stack).
3. If you need CPU state: `tools/ccs_probe.py` works on this PC with `C:\ti\ccs2110\ccs\scripting\python\run.bat tools/ccs_probe.py "C:\dyson\spi_screen\firmware\cc35xx\ccs\cc35x1e_xds110.ccxml" <abs path to .out> <breakpoint symbols>`. It connects only after a Toolbox `-Debug` flash (otherwise `Error -614`). Its first run timed out once (script timeout 8 s; probably slow first start, unconfirmed). For the demo the debug flash is never acknowledged, so the probe has nothing to attach to until the image boots far enough. It can be tried against a bisect image that does acknowledge the debug request.
4. Record the cause and fix in `docs/siv-ota.md` and add an entry to `docs/software-limitations.md` if an SDK behaviour is involved (AGENTS.md rule 11).

## Rules (same as day 1)

- No fuse command except the read-only `get_fuse_data`, no HUK, SPS or protected storage. **Stop and report on any fuse difference.**
- One task per run; do not edit `third_party/`; do not edit `docs/ROADMAP.md`; no git writes; do not open `secrets/` folders.
- Do not copy or rename an executable and run the copy (Bitdefender quarantines it).
- Record every result in `docs/board-day1-results.md` with the command, raw output lines and pass or fail.
- Owner priority: the display matters more than the Wi-Fi link, and Wi-Fi may be throttled. A blank screen after Wi-Fi uploads happened once (recovered with `LCD INIT` then `LV RESUME`; cause unknown, written up in the results file).
- Restore the product image (`scripts/flash.ps1`) when you leave the board.

## Other open items from day 1 (not SIV)

Not done: `INPUT NAV SHORT` / `INPUT FUNC LONG`, an isolated long-press check (needs audio to see the effect), boot-to-first-frame time, `spi_sim --scene app` comparison, `ASSET SAVE` of the uploaded pack, and the question what `ASSET VERIFY` checked (it printed `bytes=11260004`, not our pack). A permanent fix for the `tool_settings.json` relative paths (makefile or `flash.ps1`) is also open; I did not change any source files on day 1.

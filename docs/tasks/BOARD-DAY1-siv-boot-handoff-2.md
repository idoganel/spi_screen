# Handoff 2: SIV demo does not start on a plain boot (continue in Code Composer)

Written 2026-11-26, evening of board day 1. Continues `docs/tasks/BOARD-DAY1-siv-boot-handoff.md` (read its "Setup on this PC" first; everything there still holds). Results of the day: `docs/board-day1-results.md` (**not yet updated with anything below**). SIV procedure: `docs/tasks/SIV2-board-handoff.md`.

## The task

Find why the SIV demo prints nothing when the board starts normally, and fix it. Then run the SIV2 board handoff. The owner wants to continue this inside Code Composer, so use the CCS debug MCP (halt, registers, memory, breakpoints) where it exists. `tools/ccs_probe.py` is the fallback.

## What I found today

Two separate effects. They are easy to mix up.

1. **The image version matters to BL2.** With the same source, `-Debug` flash of **1.0.0.0** never gets the device acknowledgement (`Timeout occur while waiting for acknowledge from device before move to execution`). A `-Debug` flash of **0.0.1.0** (the product's version) is acknowledged. The only vendor-image header difference is the version field: 1.0.0.0 has bytes `01 00 00 00` at 0x24, the product and 0.0.1.0 have `00 00 01 00`. I checked that the debug action request and the programming instructions are byte-identical (md5) for 1.0.0.0 and 0.0.1.0, so the vendor image is the only input that differs. Why BL2 cares is **unknown**. TI says BL2 checks the vendor image major version against the rollback fuses, but all rollback fuses read 0 and `vendor_image_rollback_enabled` is false, so a major of 1 should pass.
2. **A plain start of the demo is silent, whatever the version.** 0.0.1.0 was flashed plain three times (once with the new ECHO command), once with a reset button press and a 90 s listen: 0 bytes every time, and `SIV INFO` / `SIV ECHO` get no reply. The same 0.0.1.0 image **runs fine when started by a `-Debug` flash**.

### Evidence table

| Image | Start | Result |
|---|---|---|
| 1.0.0.0 | plain flash (day 1) | silent after flash, several resets, a power cycle, 90 s listen |
| 1.0.0.0 | `-Debug` flash | BL2 never acknowledges. Core never reaches the debugger. |
| 0.0.1.0 | plain flash | silent |
| 0.0.1.0 | plain flash + owner pressed reset, 90 s listen | silent (`build/cons-reset-listen.txt`) |
| 0.0.1.0 | `-Debug` flash | acknowledged ("Successfully start debug mode") |
| 0.0.1.0 | probe after that `-Debug` flash | `resetISR` 0x14011686 -> `main` -> `siv_app_task` -> `UART2_open` -> `siv_hsm_open`, no halt after that (no breakpoint set). Forced halt: PC in `SysTick_Handler`, **CFSR 0, HFSR 0**. Then `SIV INFO` / `SIV STATUS` answered: `version=0.0.1.0 hsm=ready`, slot 4 `UPDATED` running, slot 5 `FAILED`. |
| 0.0.1.0 | plain reflash again | silent |
| 0.0.1.0 + ECHO | plain flash | `SIV ECHO hello` silent |
| any | bare `ccs_probe.py` attach to a plainly started core | `Error -614` (non-secure debug is closed until a signed debug request) |

The `-Debug` run used the 0.0.1.0 build **without** ECHO. The ECHO build was only started plain. The two builds differ only by the ECHO verb.

### Ruled out (adds to the list in handoff 1)

- Link step: the demo's `tiarmclang` link line is the same as the product's (`-Wl,-u,_c_int00`, `--rom_model`, same `.genlibs`). Entry `resetISR`, vectors at 0x14002000, no region overflow.
- Programming reports of the demo and the product are identical. Programming and debug action request inputs are identical across demo versions.
- `Board_init` is tiny: `Power_init`, `GPIO_init`, `DMAWFF3_init`, watchdog off, empty hook. The demo does not add anything before the app task.
- The SDK `ota_example` does not set `memory.ota` in its syscfg, so it is no reference for an OTA flash map. Its linker places exception handlers in CRAM with a comment that flash is not accessible while OTFDE is disabled. The demo keeps `Exception_handlerSpin` in flash (0x14011ad2). Not shown to matter, but if a fault happens while OTFDE is off, a handler in flash would fault again.
- The byte differences in `boot_sector_image.bin` and `programming_instructions_image.unsign.bin` are address fields of the OTA slot layout (the product has `0xFFFFFFFF` where the OTA map has real slot-2 addresses). They look expected for another flash map. Not proven harmless.

### Fuse state (read-only)

`get_fuse_data` was run once, after the 0.0.1.0 flashes and after 1.0.0.0 had been flashed earlier: `build/siv/fuses-baseline-0.0.1.0.txt`. All rollback counters read 0 (`vendor_image_rollback_protection_1/2`, WSOC, boot, vendor SBL). There is no pre-day-1 baseline, so this only shows that the flashes so far burned nothing. Compare any later read against this file and **stop and report any difference**.

## Leading hypothesis: the demo lets the CPU enter SLEEP (found late, not tested)

- Both images select `PowerWFF3_sleepPolicy` (generated `ti_drivers_config.c`: demo line 215, product line 310), the "aggressive" policy that tries SLEEP, then IDLE, then WFI.
- The **product** calls `Power_disablePolicy()` in `lvport_task` (`platform/cc35xx/lvport.c:399`). The comment says it is for DWT/SysTick profiling, so keeping the product out of SLEEP is a side effect. The **demo** makes **no `Power_*` call** at all (`grep` over `firmware/siv_demo` and `platform` found none in the demo).
- SDK guide `{ccs-resources-ai-dir}/sdks/com.ti.SIMPLELINK_WIFI_SDK/peripherals/Power.md`: SLEEP is a deep sleep with about 15 ms resume latency, and "peripheral state not retained across SLEEP - GPTimer channel configuration, UART baud rate registers, and similar state may be lost". A debugger attached at startup normally keeps the clocks running, which would explain "runs under `-Debug`, silent on a plain start".
- Why this is **not proven**: after the `-Debug` run the core did sit idle between my commands and still answered `SIV INFO`, but that may have been a debug-held clock. It does not explain why 1.0.0.0 gets no BL2 acknowledgement (effect 1). A silent plain start before any UART traffic (no `SIV BOOT` even right after the flash) is also a bit early for a sleep problem, since the app runs `UART2_open` and the first print before the first long idle. Treat it as one test, not as the answer.
- **Cheapest test:** in `siv_app_task`, right after `UART2_open`, add `Power_setConstraint(PowerWFF3_DISALLOW_SLEEP);` (needs `#include <ti/drivers/power/PowerWFF3.h>`, which `platform/cc35xx/st7789.c:12` also uses), or call `Power_disablePolicy()` in `main`. Build, plain flash, listen. One source line, no syscfg change.

## Ideas, most useful first

The hard part: the failing state (plain start) can not be attached. These make it visible.

**A. Breadcrumbs that survive into a debug session.** In a debug build of the demo, write a few progress words (stage numbers) at the start of `.siv_psram` (0x60001000, NOINIT) at: start of `main`, after `Board_init`, task start, after `UART2_open`, and from a fault handler. Flash plain, let it boot (it will go silent), then open debug **without reprogramming** (`simplelink-wifi-toolbox.exe programmer -i XDS110 -param1 LS4205DO debug --tool_settings <build>/toolbox/tool_settings.json --path_to_tdb ...ti_debug.CC35XXE.sign.bin`), attach, and read 0x60001000. That shows how far the plain start got. Unverified assumptions: PSRAM above page zero survives that reset (the product relies on it for the asset pack across soft resets; the boot chain overwrites page zero only) and the app can write PSRAM that early. If not, try the top of DRAM.

**B. LED breadcrumbs.** `firmware/cc35xx/spi_screen.syscfg` lines 5-11 show how the product binds `LED_RED/GREEN/BLUE`. Add the same to `siv_demo.syscfg` and switch one LED at each stage above. No debugger needed, and the owner can see it. It also separates "app not running" from "app running but the UART is silent", which the ECHO command can not: if the UART is dead, ECHO is dead too. **`.syscfg` files may only be changed through the SysConfig MCP (`ccs-sysconfig`), never with Write or Edit** (`{ccs-resources-ai-dir}/CCS.md`). If that MCP is not available, skip B and use A or C. The board guide says the RGB LEDs sit on VIO2 (must be 1.8V) with J19 as the LED enable.

**C. Bisect image.** Smallest `main`: `Board_init`, `UART2_open`, one `UART2_write` in a loop, no HSM, no FWU. Build it twice, with `memory.ota = true` and with `ota = false` plus the product's `vendor_specific_max_size_kb`. A plain flash of each tells whether the OTA flash map or the app is the problem. Only builds and flashes.

**D. Compare the two start modes.** In a debug-started session of 0.0.1.0 and of the product, dump what BL2 leaves behind: boot report (0x28000100, 0xcb0 bytes), `VTOR`, MPU/SAU, clock and power registers. A plain start may differ in something the demo trips over but the product does not. The product's plain start works with the same board, syscfg pins and UART.

**E. Version question.** If the major version really decides BL2's behavior, the SIV2 plan (1.0.0.0 -> 1.1.0.0 -> 1.2.0.0, same-major accept to test the commit fuse) needs another version scheme. Find the cause before changing it. Do not guess a workaround such as lowering `primary_vendor_image_version` without noting that it changes what `SIV ACCEPT` can test.

## Debugging in Code Composer

**There is no CCS project in the repo.** The only CCS file is the target configuration `firmware/cc35xx/ccs/cc35x1e_xds110.ccxml` (XDS110 serial `LS4205DO`, M33 core `APP_MCU`; its header says it only attaches after the Toolbox debug action). Builds run from `scripts/*.ps1` and `gmake`, not from CCS. CCS 21 (`C:\ti\ccs2110\ccs\theia\ccstudio.exe`) is the Theia-based IDE, so a project is not needed for debugging: open the folder and use the `.out` for symbols. I did not launch `ccstudio.exe` today, so the launch steps below are untested. The `ccs_probe.py` route is the one that ran.

**Shell:** use **PowerShell** in the CCS terminal (the repo scripts are PowerShell; I only used Git Bash for inspection). Set up the session first:

```powershell
cd C:\dyson\spi_screen
$env:PATH = 'C:\python3;' + $env:PATH            # the python on PATH is 2.7
$env:GMAKE = 'C:/ti/ccs2110/ccs/utils/bin/gmake.exe'
$env:TICLANG_ARMCOMPILER = 'C:/ti/ti-cgt-armllvm_release'
```

**Steps:**

1. Open the folder `C:\dyson\spi_screen` in `ccstudio.exe`.
2. Start the core in debug mode. A plain-flashed board can not be attached (`Error -614`). The board is plain-flashed right now, so do this first:
   ```powershell
   powershell -ExecutionPolicy Bypass -File scripts/flash-siv.ps1 -Version 0.0.1.0 -Debug
   ```
   Expect `Successfully start debug mode` in the newest log under `build/fw/toolbox-runtime/logs/`. The core is then halted at `resetISR`. This flash uses the 0.0.1.0 build with ECHO. The earlier debug run (CFSR/HFSR 0, `SIV INFO` answered) was the build without ECHO, so the ECHO build under debug is not yet checked.
3. Attach with the ccxml and load symbols from `build\siv\0.0.1.0\siv_demo.out`.
4. Useful breakpoints: `main`, `siv_app_task`, `UART2_open`, `siv_hsm_open`, `Exception_handlerSpin` (the spin loop every fault vector ends in, 0x14011ad2 in the 1.0.0.0 map; check the address in the current map). After a forced halt read `CFSR` (0xE000ED28) and `HFSR` (0xE000ED2C).
5. Fallback without the IDE, same shell (this ran today):
   ```powershell
   C:\ti\ccs2110\ccs\scripting\python\run.bat tools\ccs_probe.py "C:\dyson\spi_screen\firmware\cc35xx\ccs\cc35x1e_xds110.ccxml" "C:\dyson\spi_screen\build\siv\0.0.1.0\siv_demo.out" main,siv_app_task,UART2_open,siv_hsm_open
   ```

**Cautions:**

- **One client on the XDS110.** I believe the probe serves one debug session at a time, but I did not test two. Disconnect the CCS session before any Toolbox flash, debug flash or fuse read, and close terminals on COM8.
- **The core idles after running free.** `tools/ccs_probe.py` notes that a free-running core can become unhaltable (`-2062`) once it idles, so prefer breakpoints over run/sleep/halt.
- **The CCS MCP servers (read `{ccs-resources-ai-dir}/CCS.md` first; `CLAUDE.md` makes that mandatory before any CCS task).** `.mcp.json` in the repo root configures `ccs-debug`, `ccs-project`, `ccs-sysconfig` and `ccs-serial` (each is `mcp-server-proxy.js` run with the bundled Node under `C:\ti\ccs2110\ccs\tools\node\`). They connect only while CCStudio is running with this workspace open and AI hooks are enabled (Help -> Get Started with AI). In my session none of them were in the tool list, because the session was not started from CCS. If `mcp__ccs-debug__*` tools are missing, follow `{ccs-resources-ai-dir}/CCS-AI-FAILURE-INSTRUCTIONS.md`: tell the owner, give the three likely causes verbatim, and do not work around it by hand-editing managed files.
- **Only one CCS debug session at a time.** Call `getDebugSessions` if unsure. `getConnectedDevices` lists the probes. The board guide (`{ccs-resources-ai-dir}/boards/LP-EM-CC35X1ET/AGENTS.md`) says the debug session takes over a minute to launch, and the program must be restarted after the initial load. Both are untested here.
- **No CCS project exists, so `buildProject` does not apply.** The guide's "never run gmake directly" rule is for CCS projects (`.project`, `.cproject`, `.ccsproject`); it has an exception for builds with no CCS project, which is this repo. Keep using `scripts/build-siv.ps1`. If someone imports the demo as a CCS project later, the rule applies from then on.
- **`.syscfg` files: SysConfig MCP only.** `siv_demo.syscfg` and `spi_screen.syscfg` must not be changed with Write or Edit. Source files (`.c`, `.h`) are fine to edit. Nothing in this session edited a `.syscfg`.
- **SDK files are read-only**, including everything under `C:\ti\simplelink_wifi_sdk_10_20_00_39`. The build copies two SDK sources into `build/siv/<version>/sdk/` and adapts them (`prepare_build.py`); that copy is ours, the SDK is not touched.
- **Relevant TI guides** (the central guide points at `AGENTS.md` first, then the files in its index; the index lists `UART.md` and `GPIO.md` at the top level but they are under `peripherals/`): `{ccs-resources-ai-dir}/sdks/com.ti.SIMPLELINK_WIFI_SDK/AGENTS.md`, `.../peripherals/UART.md`, `.../peripherals/Power.md`, `.../peripherals/GPIO.md`. The SDK folder itself has no AGENTS.md, so the second location is the one that exists.
- **Debugging a plain start** (ideas A and D above) needs no debug flash: leave the board plain-flashed and use the Toolbox `debug` subcommand with `--tool_settings build/siv/<ver>/toolbox/tool_settings.json --path_to_tdb build/fw/toolbox-runtime/programmer/binaries/bl2/ti_debug.CC35XXE.sign.bin`. Not run yet. It re-runs BL2 with a debug request, so it may change the very state you want to look at.

## State of the board right now

- Flashed with the SIV demo **0.0.1.0 with the ECHO command** (plain flash, no debug). It is silent on COM8. **The product image is not restored.**
- The SIV flash map is in effect: the asset pack and saved Wi-Fi settings are erased, and the PSRAM demo pack and Wi-Fi join are gone.
- To restore: `scripts/flash.ps1 -Serial LS4205DO`. Before it, check that `build/fw/toolbox/tool_settings.json` holds absolute paths (see handoff 1). `build/fw` and `build/fw-product-backup` were not touched today.
- Close any terminal on COM8 before a console command or a Toolbox operation.

## What changed in the repo today

- `firmware/siv_demo/app/siv_app.c`: new verb `SIV ECHO <text>` at the top of `siv_app_command`. It prints `SIV DATA echo=<text>` and then `SIV ECHO OK`, touches no HSM, flash or FWU state. The owner asked for it. It is not documented yet (`docs/siv-ota.md`, `docs/tasks/SIV2-board-handoff.md`), and rule 1 says one task per run, so the reviewer decides whether to keep it.
- No other source or doc file was edited. No git writes.
- New artifacts: `build/siv/0.0.1.0/` (the ECHO build), `build/siv-build-0.0.1.0.txt` and `...-echo.txt`, `build/flash-siv-0.0.1.0*.txt`, `build/probe-siv-0.0.1.0.txt`, `build/probe-siv-plain.txt`, `build/cons-reset-listen.txt`, `build/siv/fuses-baseline-0.0.1.0.txt`. Toolbox logs are in `build/fw/toolbox-runtime/logs/`: the failed 1.0.0.0 `-Debug` flash is `11262026135856_swt.log`, the working product `-Debug` flash is `11262026140031_swt.log`. Today's 0.0.1.0 debug flash is the log from about 17:10.
- `build/siv/0.0.1.0/siv_demo.out` is the ECHO build. The probe run on the non-ECHO build used the earlier `.out`; rebuild the non-ECHO source if you need exact symbol addresses from that run.

## Rules (same as day 1)

- No fuse command except read-only `get_fuse_data`, no HUK, SPS or protected storage. Stop and report on any fuse difference.
- Do not edit `third_party/` or `docs/ROADMAP.md`. No git writes. Do not open `secrets/` folders.
- Do not copy or rename an executable and run the copy (Bitdefender quarantines it).
- Physical actions (reset button, replug, wiring) need the owner's permission. A reset the debugger does while attached is part of the debug flow. Flashing board #2X does not need permission.
- Record every result in `docs/board-day1-results.md` with the command, raw output lines and pass or fail. Record the cause and fix in `docs/siv-ota.md`, and in `docs/software-limitations.md` if an SDK behavior is involved (AGENTS.md rule 11).
- Owner priority: the display matters more than the Wi-Fi link. Restore the product image when you leave the board.

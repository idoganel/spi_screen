# Agent instructions (Codex and other coding agents)

LVGL display proof of concept for a custom dryer fan: TI CC35xx (LP-EM-CC35X1ET, board #2X) driving a 240x240 ST7789 over SPI, plus a Windows simulator running the same UI code. Read `docs/PLAN.md` before your first task. Tasks are identified by ID in `docs/ROADMAP.md`; each has a spec in `docs/tasks/<ID>.md`.

## Rules

1. **One task per run.** Do only the task ID you were given. If you find something else that needs fixing, note it in your final message instead of fixing it.
2. **Boundaries:**
   - `ui/` is shared UI code. It includes only `lvgl.h`, `ui/` headers and the C standard library. Never TI headers, Win32 headers, FreeRTOS or OS calls.
   - `sim/` is the Windows simulator. Win32/LVGL Windows driver code lives only there.
   - `platform/cc35xx/` and `firmware/cc35xx/` hold all target code. TI SDK/FreeRTOS headers only there.
   - `config/lv_conf.h` is shared by both builds; host/target differences go through `SPI_TARGET_CC35` / `SPI_TARGET_HOST` macros set by the build.
3. **Vendored code:** `third_party/lvgl/` is LVGL v9.6.0, read-only. Do not edit it; configure it through `config/lv_conf.h`. If a change seems unavoidable, stop and report it.
4. **Read-only references:** `C:/Users/ido42/Documents/Repos/doom_cc35/` (previous project on the same chip: working ST7789 driver, build system, chip limits) and everything under `C:/ti/`. Copy and adapt from doom_cc35, never edit it. Never open any `secrets/` folder in either repo.
5. **Before finishing:** run `powershell -ExecutionPolicy Bypass -File scripts/check.ps1` (once it exists). It must pass. For firmware tasks also run `scripts/build-fw.ps1`. If the task needs hardware, say exactly what to test on the board and what output to expect.
6. **No git writes.** Don't commit, branch, stash or reset; the reviewer commits. No hardware access (no COM ports, no flashing, no debug probe) and no network access.
7. **CC35xx memory rules** (details in `docs/PLAN.md` and doom_cc35 `docs/chip-limits.md`):
   - Host DMA never reads PSRAM or flash.
   - **16-bit SPI DMA from DTCM is broken** (every other word zeroed). 8-bit and 32-bit DMA from DTCM work. Any DMA source in DTCM must use 8-bit (or 32-bit) SPI frames.
   - DMEM (`.internalRAM` sections, 0x28000000) runs at 80 MHz; DTCM (0x20000000) at 160 MHz.
   - The SDK SPI DMA job limit is 16383 bytes (16382 for 16-bit frames).
   - No `printf` in per-frame paths; use counters/stats printed on request.
   - Memory budgets: after a firmware build, `scripts/memmap.ps1 -Variant <name>` (or `python tools/memmap.py --map A --variant a --map B --variant b` to compare builds) breaks every region down by subsystem (LVGL, UI, assets, display, SDK, RTOS, network). Use it for before/after tables; refresh `docs/memory-map.md` with `-Document` when a task changes memory placement.
8. **Style:** C11, 4-space indent, `snake_case`, a module prefix per file (`st7789_`, `lvport_`, `ui_fan_`, `sim_`). Comments explain *why*, not *what*. 0 warnings in our files.
9. **Antivirus-friendly tooling:** the owner's antivirus (Bitdefender) flags bursts of generated inline PowerShell. Prefer your patch/edit tool for file edits. Run builds and tests through the plain scripts (`scripts/*.ps1` via `-File`, `cmake`, `ctest`). Don't put large C blocks or Win32 API calls inside shell command lines. If a command is blocked with `Access is denied`, report it, don't retry variants.
   - **Never copy or rename an executable and run the copy** (e.g. `Copy-Item spi_sim.exe before.exe; before.exe ...`). Bitdefender kills and quarantines it (happened in F3, 2026-11-17). For before/after comparisons, run the normal build first and save its *output* (text/BMP) before changing code, or build the reference into a separate CMake build directory through the normal toolchain; run only executables produced in place by the build.
10. **Chip-limits log:** when the CC35xx silicon or SDK limits a design or forces a workaround that is not already in doom_cc35 `docs/chip-limits.md`, add an entry to `docs/chip-limits.md` here (scenario, limit, cost, what we did, evidence).
11. **SDK workaround log:** whenever code changes, wraps, bypasses or works around TI SDK behaviour (driver register pokes, symbol renames, replaced SDK calls, generated-file overrides), add or update its entry in `docs/software-limitations.md` (SDK behaviour, what we do, where, why, upgrade check).

## Environment

- Windows 11; PowerShell 5.1 and Git Bash.
- Host: CMake 4.2+, MSVC 19.51 (VS 2026 Build Tools), always 32-bit: `cmake -A Win32` (matches the target's 32-bit pointers). Builds go under `build/`.
- Firmware: TI Clang 4.0.4 LTS (`C:/ti/ti_cgt_arm_llvm_4.0.4.LTS`), SimpleLink Wi-Fi SDK 10.20.00.39 (`C:/ti/simplelink_wifi_sdk_10_20_00_39`), SysConfig 1.28 (`C:/ti/sysconfig_1.28.0`), CCS 21 gmake (`C:/ti/ccs2100/ccs/utils/bin/gmake.exe`), Wi-Fi Toolbox 4.3.23 (`C:/ti/simplelink_wifi_toolbox_win_4_3_23`).
- Board TRM text extract: `C:/Users/ido42/Documents/Repos/doom_cc35/build/trm.txt`.

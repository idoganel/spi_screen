# Roadmap

| ID | Task | Status |
|---|---|---|
| S1 | Windows simulator, shared LVGL config, first fan UI, `check.ps1` | done (host) |
| F1 | Firmware skeleton for board #2X, 240x240 ST7789 bring-up, DTCM 8-bit DMA path, transport bench | done on board #2X (no panel; visuals pending) |
| F2 | LVGL on the board: port, three transport modes, sysmon stats, same UI as the simulator | done on board #2X (no panel; visuals pending), see `docs/benchmarks.md` |
| V1 | Visual check on a board with the panel: `LCD TEST`, `LCD SRC *`, fan UI in all three `LV MODE`s | waiting for hardware |
| F2b | Profile the fan scene's ~12 ms render (which draw tasks dominate) and cut it | built, host-measured; awaiting board confirmation |
| F3 | Rotary encoder input (optional) | planned |

S1 config follow-up for F2: measure the 64 KiB LVGL pool, Montserrat 14/20/48,
sysmon/observer and complex SW renderer on target; supply tick and memory
placement hooks. Host uses `LV_OS_WINDOWS` (required by the vendored Windows
driver) and host-only keyboard/textarea/buttonmatrix IME dependencies; CC35
uses `LV_OS_NONE` with those widgets disabled. See README for the S1 spec
deviation and headless transport measurement conventions.

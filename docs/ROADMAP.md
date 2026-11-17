# Roadmap

| ID | Task | Status |
|---|---|---|
| S1 | Windows simulator, shared LVGL config, first fan UI, `check.ps1` | done (host) |
| F1 | Firmware skeleton for board #2X, 240x240 ST7789 bring-up, DTCM 8-bit DMA path, transport bench | done on board #2X (no panel; visuals pending) |
| F2 | LVGL on the board: port, three transport modes, sysmon stats, same UI as the simulator | done on board #2X (no panel; visuals pending), see `docs/benchmarks.md` |
| V1 | Visual check on a board with the panel: `LCD TEST`, `LCD SRC *`, fan UI in all three `LV MODE`s | waiting for hardware |
| F2b | Profile the fan scene's ~12 ms render (which draw tasks dominate) and cut it | done on board #2X: sweep render -38%, realistic leaves 77% CPU idle (`docs/benchmarks.md`) |
| F3 | Rotary encoder input (EC11 on GPT1 QDEC, LaunchPad buttons as stand-in), interactive fan screen | done on board #2X via console `INPUT` (buttons/EC11 need someone at the board); idle screen 76% CPU free |
| A1 | Asset pack format (LZ4, 34-row bands, wire-order pixels) + host converter via ffmpeg, simulator playback | done (host), see `docs/assets.md` |
| A2 | Board playback: test pack built into flash first, then in PSRAM (+ UART upload); full-screen video direct to panel, animations in LVGL | done on board #2X: 30 FPS video, 0 late frames (`docs/assets.md`) |
| A3 | OTA over Wi-Fi: station join (guest network `Tira`), HTTP POST of a pack into PSRAM, verify, play; PSRAM only (owner 2026-11-17) | done on board #2X: 484 KB/s HTTP upload, 30 FPS playback with Wi-Fi up (`docs/wifi.md`) |
| A4 | Video on the board: 5 s @ 30 FPS full-screen and in-UI animations | done: 30 FPS full-screen and in-UI animation, also with Wi-Fi traffic (`docs/assets.md`, `docs/wifi.md`) |

S1 config follow-up for F2: measure the 64 KiB LVGL pool, Montserrat 14/20/48,
sysmon/observer and complex SW renderer on target; supply tick and memory
placement hooks. Host uses `LV_OS_WINDOWS` (required by the vendored Windows
driver) and host-only keyboard/textarea/buttonmatrix IME dependencies; CC35
uses `LV_OS_NONE` with those widgets disabled. See README for the S1 spec
deviation and headless transport measurement conventions.

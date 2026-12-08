# How the CC35xx display demo works

This project started as a proof of concept for a dryer-fan display. The board runs a fan interface, plays clips with sound, and can verify a firmware update over Wi-Fi while the clip plays. A 16 MB main-flash build can also install updates. The same LVGL interface code runs in a Windows simulator, which makes it possible to work on scenes and interactions away from the board. [Original plan](../PLAN.md) · [Roadmap](../ROADMAP.md) · [16 MB product build](../siv-ota.md#16-mb-product-install-o1c)

For interactive walkthroughs and the full chapter text in one page, open the [HTML course](cc35xx-explainer.html) in a browser.

## Read by question

| Question | Explainer |
| --- | --- |
| How does changing a fan value produce new pixels on Windows or on the ST7789? | [LVGL and the display](lvgl-and-display.md) |
| Where do buffers live, and how do bytes move from each source to the hardware? | [Memory layout, buffers, and data paths](memory-layout.md) |
| Where do clip pixels come from, and how does the board send a frame with so little fast RAM? | [Video pipeline](video-pipeline.md) |
| How does sound drive frame timing, and what changes in silent playback? | [Audio and frame pacing](audio-and-frame-pacing.md) |
| What happens to an asset upload, a firmware verification, or an install? | [Wi-Fi, OTA, and flash](wifi-ota-and-flash.md) |
| What does each demo-panel action send, and how does it finish or recover? | [Demo panel](demo-panel.md) |
| What do the graphs and reports measure, and what did the board tests show? | [Telemetry and benchmarks](telemetry-and-benchmarks.md) |

## Three programs you can run

| Program | Where it runs | What it does |
| --- | --- | --- |
| **Windows simulator** | PC, built with CMake as `spi_sim.exe` | Runs the shared UI with a window or headless image capture. The simulator supplies its own display, input, and timing. [Simulator entry point](../../sim/sim_main.c) · [Build and run](../../README.md#build-and-check) |
| **Demo panel** | PC, launched with `tools/demo_gui.py` | Operates a real board over its UART console and Wi-Fi. It plots telemetry the firmware sends and can record a session for replay. [Panel guide](demo-panel.md) |
| **CC35xx firmware** | LP-EM-CC35X1ET LaunchPad | Boots FreeRTOS, runs the display and media paths, drives the fan, and serves the supported Wi-Fi routes. [Firmware entry point](../../firmware/cc35xx/app/main_app.c) |

```mermaid
flowchart LR
    GUI[PC demo panel]

    subgraph PC[Windows simulator]
        UIS[Shared UI code] --> WIN[Window or headless capture]
    end

    subgraph CC[CC35xx firmware]
        CON[Firmware console] --> UIT[Shared UI running in LVGL]
        CON --> MED[Direct media player]
        CON --> FAN[Fan PWM and tach]
        HTTP[Firmware HTTP service] -->|Asset upload| AS[(PSRAM pack)]
        AS --> MED
        HTTP -->|Firmware update| OTA[Verify or stage for next boot]
        UIT --> BUF[LCD driver and draw buffers]
        MED --> BUF
    end

    GUI -->|UART commands| CON
    CON -->|UART telemetry and replies| GUI
    GUI <-->|HTTP over Wi-Fi| HTTP
    BUF -->|SPI1| LCD[ST7789 panel]
    MED -->|I2S| DAC[External audio module]
```

The simulator and firmware each run their own copy of the shared C UI. On the board, LVGL and the direct player take turns using the LCD buffers. During direct playback, the firmware supplies the sound and picture while the PC panel issues commands, transfers data, and displays measurements. The diagram shows the PSRAM clip source used by the **RAM** selector. The built-in **Flash** source and the other media stores are shown in the [video pipeline](video-pipeline.md). [Buffer ownership in the firmware](../../platform/cc35xx/lcd_buffers.c) · [Shared UI entry points](../../ui/ui_app.c)

## Follow one demo from click to result

1. The demo panel opens the board console and learns the firmware's capabilities. UART carries commands and sampled stats. HTTP carries the asset and update payloads and handles requests such as a playback stop. [Demo panel](demo-panel.md)
2. Choose **RAM** and press **Video + audio + update**. The panel selects the PSRAM pack, uploading one if needed, then pauses the LVGL scene and starts the clip. The CPU reads compressed media and decodes it into bands. The board uses direct memory access (DMA) to move those pixels from internal RAM to the ST7789. [Video pipeline](video-pipeline.md)
3. The board feeds the external audio module through I2S. Audio progress sets which video frame is due. The panel starts a capped verification request after it observes playback. The firmware authenticates the update in chunks while the media tasks continue. [Audio and frame pacing](audio-and-frame-pacing.md) · [Wi-Fi, OTA, and flash](wifi-ota-and-flash.md)
4. At the end, the panel resumes LVGL. The live display shows samples of the run, the play reply contains per-play totals, and a recorded session can include a board trace for frame gaps. Each answers a different timing question. [Telemetry and benchmarks](telemetry-and-benchmarks.md)

The separate **Install** action writes an inactive application slot and stages it for a reboot. When that slot needs erasing, the default 16 MB install path pauses audio. Audio-clocked video can then hold its picture until the erase finishes. The verify highlight leaves both application slots untouched. [Update lifecycle](wifi-ota-and-flash.md) · [Install-during-video results](../benchmark-experiments.md#install-while-a-video-plays-erase-in-the-video-vs-pre-erased-slot-board-2x-2026-12-04)

## Hardware behind the flows

| Piece | What to picture |
| --- | --- |
| **LP-EM-CC35X1ET** | The Cortex-M33 runs application C code and FreeRTOS tasks. The Wi-Fi stack and hardware security module also participate in an update. [Startup and task priorities](../../platform/cc35xx/bringup.h) · [Wi-Fi update implementation](../../platform/cc35xx/ota/ota_verify.c) |
| **DTCM and DMEM** | Data tightly coupled memory (DTCM) is the fast internal memory used by the default 8-bit video DMA path. DMEM is the larger internal data RAM and can also supply pixel DMA. The chip's 16-bit SPI DMA path from DTCM corrupts pixels, which is why transfer width and buffer placement are paired. [Linker regions](../../firmware/cc35xx/cc35xx_freertos.cmd) · [DTCM SPI DMA limit](../chip-limits.md#1-8-bit-spi-dma-from-dtcm-works-16-bit-does-not) |
| **Stacked PSRAM** | 8 MiB of pseudostatic RAM stacked with the ET die. Depending on the build, it holds uploaded packs, benchmark traces, heap space, and the optional external-flash streaming ring. The CPU reads media from here and decodes it into internal buffers before the host DMA reads the pixels. [PSRAM sections](../../firmware/cc35xx/cc35xx_freertos.cmd) · [Memory map](../memory-map.md) |
| **Main flash** | Stores boot firmware, the application, and persistent data. The 16 MB part replaces the original 4 MB part and gives the full application two OTA slots. A build may also include a clip inside the application image. [Main flash on the board](../pinout.md#main-flash-not-a-header-pin) · [Built-in media](../assets.md#16-mb-built-in-clip) |
| **Optional SPI0 flash** | A second flash chip for media experiments. Its bus is separate from the SPI1 panel link, and its storage is separate from the application slots in main flash. [External flash wiring](../pinout.md#x1-external-flash-optional-spi0-on-vio2) · [Streaming design](../assets.md#x2-external-flash-packs-uart-upload-and-streaming-playback) |
| **240 × 240 ST7789** | The firmware sends address-window commands and RGB565 pixels over SPI1. The controller stores the displayed pixels in its own display RAM, which lets the firmware update just part of the screen. [Panel wiring](../pinout.md#lcd-adafruit-154-240x240-st7789-product-3787) · [LVGL and display](lvgl-and-display.md) |
| **Audio, input, and fan** | I2S carries audio samples to the external PCM5100A module. Buttons feed the UI on the LaunchPad. The fan driver outputs PWM and measures tach edges to read RPM, so commanded duty and measured speed are separate values. [Current pinout](../pinout.md) · [Fan driver](../../platform/cc35xx/fan.c) |

### How the fan gets its command and reports speed

The demo panel sends `FAN <percent>` over the console. The live fan screen can call the same driver through a UI callback. The driver sets the compare value for a timer-generated PWM signal on GPIO18. For example, a 66% command sets the duty to roughly two thirds of each PWM period. The tachometer measures the resulting speed. The panel reset moved to GPIO11 when the fan took GPIO18. [Fan console](../../platform/cc35xx/fan_console.c) · [Timer and duty code](../../platform/cc35xx/fan.c) · [Board UI callback](../../platform/cc35xx/lvport.c) · [Current wiring](../pinout.md#by-function)

On this board the tachometer gives two pulses per revolution. The current firmware timestamps falling edges on GPIO10 in a GPIO interrupt, after the bench found that GPT1 capture never fired. With evenly spaced pulses, 33⅓ falling edges per second corresponds to about 1,000 RPM. The driver estimates speed over several pulses and uses their median spacing to account for stray edges. The live scene reads that estimate every 250 ms. [Tach calculation](../../platform/cc35xx/fan.c) · [Tach pulses per revolution](../../platform/cc35xx/fan.h) · [GPT1 finding](../chip-limits.md#12-gpt1-period-capture-never-fired-on-the-fan-tach-d9-cause-not-found)

## Identify the build before comparing runs

The default **4 MB product** includes the display and media features. With `CC35_SIV_OTA=1`, it can verify an update. The **4 MB lite OTA** build uses smaller flash allocations to fit an install-capable image with a reduced UI. The **16 MB product** has two full application slots and supports both verify and install. `CC35_DEMO=1` enables the demo preset, while the embedded pack and optional features depend on the build inputs. [Makefile defaults](../../firmware/cc35xx/makefile) · [Build variants and flash maps](../siv-ota.md)

For a board run, `BENCH INFO` identifies features such as the OTA mode, media priority setting, video transfer path, and enabled demos. `OTA STATUS` identifies the running slot and trial state on install-capable builds. For example, the full product defaults to media priority 8 and audio priority 9, while the HTTP worker runs at priority 1. The lite image uses a different priority configuration. Those settings matter when comparing simultaneous video and verification. [Capability output](../../firmware/cc35xx/app/main_app.c) · [Media priorities](../../platform/cc35xx/bringup.h) · [HTTP worker](../../platform/cc35xx/web.c)

Use the source links for implemented behavior and defaults. The benchmark links name the conditions of previous measurements. A timing result from a particular clip, source, flash chip, or firmware build describes that run. The [GAP1 board result](../benchmark-experiments.md#install-while-a-video-plays-erase-in-the-video-vs-pre-erased-slot-board-2x-2026-12-04) also records when the frame-gap measurement was corrected, which matters when reading older timing tables.

## Find the implementation

| Path | Start here for |
| --- | --- |
| [`ui/`](../../ui/) and [`config/lv_conf.h`](../../config/lv_conf.h) | Shared UI, scenes, widgets, and LVGL configuration. |
| [`sim/`](../../sim/) and [`CMakeLists.txt`](../../CMakeLists.txt) | Windows integration, capture, and host build. |
| [`platform/cc35xx/`](../../platform/cc35xx/) and [`firmware/cc35xx/`](../../firmware/cc35xx/) | Board drivers and task entry points, SysConfig, the linker map, and the firmware build. |
| [`assets/`](../../assets/) and [`tools/assetpack/`](../../tools/assetpack/) | Pack reader, video and audio decoding, playback scheduling, and the host-side pack writer. |
| [`tools/demo_gui/`](../../tools/demo_gui/) and [`platform/cc35xx/sys_stats.c`](../../platform/cc35xx/sys_stats.c) | Demo-panel actions and reports, plus the firmware counters behind them. |

The starting notes are [GUI breakout](gui-brakeout.md) and [video breakout](video-brakeout.md). The chapter links above lead to the corresponding walkthroughs with source and benchmark references.

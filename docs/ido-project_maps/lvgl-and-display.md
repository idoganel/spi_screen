# From fan controls to pixels on the ST7789

The CC35xx uses LVGL to draw the fan interface in small regions of RAM. The display controller keeps the complete picture in its own graphics RAM (GRAM), so changing a label requires sending only the pixels that cover the label and any objects redrawn with it. The Windows simulator calls the same UI code and supplies its own display and input drivers. [Shared LVGL configuration](../../config/lv_conf.h) · [Board display port](../../platform/cc35xx/lvport.c) · [Simulator](../../sim/sim_main.c)

## Follow a speed change

In the firmware's boot `fan` scene, `live` is the profile for a connected fan. An encoder-style step, such as a console `INPUT` injection, is applied in the LVGL task. `ui_fan` calls the shared `ui_ctrl` rules to change the focused value. A click cycles through speed, mode and heat. Speed clamps to 0–100%, mode wraps through OFF, COOL, WARM and HOT, and heat clamps to 0–3. Mode and heat are UI setpoints. The temperature label uses a demo value. [Input adapter](../../platform/cc35xx/input_lvgl.c) · [Setpoint rules](../../ui/ui_ctrl.c) · [Fan UI](../../ui/ui_fan.c)

Changing speed in `live` calls the board's `fan_set_duty()` hook. The fan driver sets the PWM duty, and the board feeds the UI measured tachometer RPM and commanded duty every 250 ms. The large number shows RPM while the arc and caption show duty. A `sweep` or `realistic` profile drives the widgets with sample values for repeatable rendering workloads. [Fan command and feedback](../../platform/cc35xx/lvport.c#L197-L222) · [Fan driver](../../platform/cc35xx/fan.c#L213-L255) · [Demo profiles](../../ui/ui_demo.c)

```mermaid
flowchart LR
    E[Speed step] --> U[Shared fan UI]
    U -->|Live speed hook| P[Board PWM driver]
    P -->|Measured RPM and duty sampled at 4 Hz| U
    U -->|Changed arc or label| L[LVGL dirty rectangles]
    L --> H[Windows display or capture]
    L --> B[Board draw buffers]
    B -->|DMA over SPI1| G[ST7789 graphics RAM]
```

The current LaunchPad configuration uses two GPIO buttons. The default build emits typed NAV/FUNC short and long events for the separate `app` scene, which runs the watch, fan and video UI state machine. Its board glue drives fan PWM and counts the video, melody and power-profile hook calls. Full-screen demo playback goes through `ASSET PLAY`. The legacy button build maps the two buttons to encoder-style events. The earlier EC11 hardware decoder was removed when its timer and pins were repurposed. [Button wiring and modes](../hardware.md#f3-knob-and-buttons) · [Current button task](../../platform/cc35xx/input.c) · [App hooks](../../platform/cc35xx/demo_app.c) · [Video pipeline](video-pipeline.md)

## What runs on Windows and on the board

| Entry point | What runs | What to use it for |
|---|---|---|
| `spi_sim.exe` | Windows window, pointer and keypad drivers, and the shared UI. Arrow keys and Enter can edit the fan widgets. The simulator defaults to `sweep` and supplies a model for `live` fan RPM. | Try scene layout, focus, interaction and animation. |
| `spi_sim.exe --dump …` | An in-memory 240×240 capture. A simulated tick advances in 16 ms steps and renders the final remainder before saving a BMP. Its flush callback copies dirty rectangles into the capture using the supplied row stride. | Reproduce a screen state and compare the visible result of `rgb565` and `rgb565s`. |
| `spi_sim.exe --bench …` | The same in-memory display. `QueryPerformanceCounter` measures the LVGL timer handler and refresh, including the capture copy. Scene stepping occurs before the timer starts. | Compare host render work and pixel payload. Target SPI latency and DMA overlap require board data. |
| Full CC35xx firmware | A FreeRTOS task named `lvgl` drives timers, scenes and flushes. The RTOS supplies ticks and the task normally budgets 16 ms per update, yielding when a refresh already took longer. | Measure the real panel, transport and task contention. |

The host build selects `LV_OS_WINDOWS` for the native Windows driver. The full board build uses `LV_OS_NONE` inside LVGL and serializes display operations through the FreeRTOS task and its request/reply queue. The reduced 4 MB OTA lite build has its own status display path. The 16 MB demo build enables the optional LVGL demo scenes by default. [Simulator entry points](../../sim/sim_main.c#L372-L490) · [Windows window and keys](../../sim/sim_main.c#L531-L615) · [Board task and pacing](../../platform/cc35xx/lvport.c) · [Build configuration](../../firmware/cc35xx/makefile)

## From a dirty rectangle to a pair of buffers

1. **Invalidate the affected object.** Setting a changed RPM label or duty arc tells LVGL to redraw the area. The fan icon can invalidate its own small region as it rotates. LVGL redraws the objects needed to produce the final pixels for the dirty area. [Fan widget updates](../../ui/ui_fan.c#L209-L269)
2. **Render the area into a partial buffer.** A draw buffer is storage for one chunk of pixels. Its row stride is the byte distance from one row to the next. The board requires packed rows (`width × 2` for RGB565), so a 100-pixel-wide rectangle has 200-byte rows and a 240-pixel-wide band has 480-byte rows. A chunk can be taller than 34 rows if it is narrow enough to fit the byte capacity. [Packed stride configuration](../../config/lv_conf.h#L44-L46) · [Flush validation](../../platform/cc35xx/lvport.c#L99-L126)
3. **Hand one buffer to the driver while LVGL uses the other.** The flush callback gives the driver the rectangle coordinates and starts an asynchronous write. A wait callback synchronizes reuse with DMA completion. The port drains the last band before handing the display to another owner. This arrangement can overlap CPU rendering with the previous DMA job while preserving each buffer's contents. [Flush, wait and drain](../../platform/cc35xx/lvport.c#L78-L127) · [Shared buffer allocation](../../platform/cc35xx/lcd_buffers.c)

Each buffer holds `240 × 34 × 2 = 16,320` bytes, just below the SDK's 16,383-byte DMA job limit (16,382 for whole 16-bit frames). A full redraw needs seven 34-row bands and a final two-row band. The code allocates one pair in DTCM and one in DMEM, 32,640 bytes per pair, so the same firmware can switch transport modes. [Buffer geometry](../../platform/cc35xx/st7789_math.h) · [Transport contract](../firmware.md#transport-contract)

## Why the same pixel has three transport modes

RGB565 is one 16-bit value per pixel, with five bits for red, six for green and five for blue. A native red pixel is `0xF800`. The little-endian CPU stores it as `00 F8`, while the ST7789 expects `F8 00` on the wire. The CC35xx can send those bytes in order as two 8-bit SPI frames or send a native value as one 16-bit SPI frame. DTCM, the CPU's fast tightly coupled data memory, works for 8-bit DMA transfers. Its 16-bit SPI DMA mode corrupts every other word. DMEM supports the 16-bit mode. [Board plan and silicon measurements](../PLAN.md#pixel-transport-the-question-this-poc-answers) · [Driver selection rules](../../platform/cc35xx/st7789_math.c#L33-L58)

| `LV MODE` | LVGL draws into | Pixel order sent to the driver | SPI frames |
|---|---|---|---|
| `dtcm8s` (default) | DTCM | LVGL renders swapped RGB565, already high byte first in memory. | 8 bit |
| `dtcm8c` | DTCM | LVGL renders native RGB565, then the flush path swaps the two bytes of each pixel in place. | 8 bit |
| `dmem16` | DMEM | LVGL renders native RGB565, which the controller shifts out high byte first in 16-bit mode. | 16 bit |

All three carry two bytes per pixel at the same SPI clock. Their differences are CPU memory access, swapping, and transport setup. Host DMA can read the on-chip draw buffers. A driver write sourced from flash or PSRAM needs a CPU staging copy. The direct video player has its own `CC35_VIDEO_XFER` setting and normally sends wire-order decoded pixels from DTCM (`host8`). The experimental video `host16dmem` path had a frozen picture in board testing. The LVGL `dmem16` path has separate, successful board measurements. [Mode table](../../platform/cc35xx/lvport_model.c#L8-L10) · [Staging logic](../../platform/cc35xx/st7789.c#L421-L438) · [Video transfer trial](../benchmark-experiments.md#vp1-single-variant-sweep-board-2x-2026-11-28) · [LVGL measurements](../benchmarks.md#f4-window-commands-and-wire-rate-board-2x-2026-11-18)

## What the SPI driver sends

The driver first sets a column range (`CASET`), a row range (`RASET`) and memory-write mode (`RAMWR`). It puts the short command bytes and arguments into the SPI FIFO by polling. When the next band is directly below the current pixels and has the same left edge and width, the driver can continue the original window. Skipped or disjoint bands force a new window. DMA moves the longer pixel payload to the SPI transmit FIFO. The controller advances its write cursor in GRAM as bytes arrive, and untouched pixels keep their prior values. [Window setup and write](../../platform/cc35xx/st7789.c#L757-L803) · [Window continuation predicate](../../platform/cc35xx/st7789_math.c#L9-L23)

SPI1 connects SCLK, MOSI, chip select and D/C to the panel. The board also drives panel reset on GPIO11, and the panel's MISO is unwired. An older SDK-driven pixel transfer consumed both transmit and receive DMA channels and could cancel the whole job when the unused RX FIFO overflowed under contention. The default driver uses TX-only DMA for pixels and signals completion from the transmit side. The SDK still opens the peripheral, and `CC35_LCD_DMA_SDK=1` selects the old pixel path for comparison. [Current panel wiring](../hardware.md#panel-adafruit-154-240x240-st7789-product-3787--verified-2026-11-18) · [TX-only design and board results](../software-limitations.md#6-tx-only-lcd-dma-in-use-m1d)

At 40 MHz the raw payload ceiling is `40,000,000 ÷ 8 = 5,000,000 B/s`. A full 240×240 RGB565 picture is 115,200 bytes, so the wire alone takes 23.04 ms, about 43.4 frames/s at the theoretical limit. In the F4 board run a prefilled `dtcm8` transfer took 23.29 ms and the full-screen `dtcm8s` LVGL scene ran at 39.3 FPS. Full frames pay for the first band's rendering before any DMA can run, plus driver and scheduling overhead. A small changing area moves fewer bytes, so the fan can update at approximately the task's 16 ms cadence when drawing fits that budget. A static fan screen can show zero refresh FPS while the picture remains stable. [Wire and full-render measurements](../benchmarks.md#f4-window-commands-and-wire-rate-board-2x-2026-11-18) · [Idle and fan measurements](../hardware-profile.md#cpu-and-frame-rate)

## How full-screen video takes over and gives the display back

LVGL and the video player take turns owning the draw-buffer pairs and the panel. `LV PAUSE` drains outstanding pixels and releases LVGL's claim. `ASSET PLAY` also asks the LVGL task to pause and then claims the buffers as `LCD_BUFFERS_BENCH`. After playback, the player releases its claim. If the display was already paused, it stays paused until the caller sends `LV RESUME`. On resume, LVGL reclaims the buffers and invalidates the active screen, so the first render repaints over the clip. Embedded LVGL asset scenes follow the ordinary LVGL draw path. [Pause and resume operations](../../platform/cc35xx/lvport.c#L345-L395) · [Playback and buffer handoff](../../platform/cc35xx/asset_player.c) · [Video pipeline](video-pipeline.md)

[System overview](README.md) · [Demo panel controls](demo-panel.md) · [Telemetry and benchmarks](telemetry-and-benchmarks.md)

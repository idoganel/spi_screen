# Six WS2812B LEDs on SPI0

The 16 MB demo starts the strip in AUTO at 25% brightness. The LCD, fan,
I2S and buttons keep the [product pinout](pinout.md). The LED task has
passed host tests and an unsigned firmware build. The [board retest](#board-retest)
is pending.

## Original bench results, 2026-12-18

**The bench sustained 29.93 updates/s under full-screen LVGL, I2S and Wi-Fi
load. During video playback the animation froze for the entire clip.**

Board #2X (LS420DOM, 16 MB W25Q12PW) ran the LED bench built from
`359e541` plus the working-tree changes, version `0.6.0.1`. The fan was
disconnected. The owner saw the cyan animation clearly on six WS2812B
LEDs through the generic bidirectional 1.8 V to 5 V converter on GPIO29.
No scope measurements were taken. The frame counter measures successful
SPI transfers. The strip provides no acknowledgment.

### CPU and display load

The light-load comparison used the live fan screen and two five-second
windows. Under heavy load, each run combined `LV SCENE full`, a 440 Hz
I2S tone at 22.05 kHz and a local Wi-Fi OTA verification of 1,774,016
payload bytes with a 250 KB/s cap. The tone was a stand-in for music.
All three runs used the following command with the board's local IP.
Each verification passed without staging an update or writing flash.

```text
python -B tools/siv_push.py <board-ip> build/mb16/update-0.4.0.0.siv --verify --rate 250
```

| Measurement | LED OFF | LED RUN |
| --- | ---: | ---: |
| Light load, CPU idle | 96.98% | 96.68% |
| Light load, console task CPU | 0.84% | 1.07% |
| Heavy load, CPU idle | 6.19% | 6.53% |
| Heavy load, console task CPU | 2.63% | 2.93% |
| Heavy load, LCD frames/s | 36.42 | 36.30 |
| Heavy load, LED frames / elapsed time | 0 / 9.705 s | 298 / 9.956 s |
| Heavy load, OTA verification throughput | 185 KB/s | 181 KB/s |
| Heavy load, audio underruns / SPI errors | 0 / 0 | 0 / 0 |

CPU percentages use the per-task rows from `SYS CPU`. Only one pair of
runs was measured per workload. The console task used about 0.3 percentage
points more CPU under heavy load, but total idle time also varied. These
samples cannot isolate the exact LED cost.

### Video playback failure

With `LED RUN` active, `ASSET PLAY v_real 2` played the five-second PSRAM
clip twice with 44.1 kHz stereo audio and concurrent Wi-Fi verification.

| Measurement | Result |
| --- | ---: |
| Video frames presented / late / dropped | 300 / 0 / 0 |
| Mean / longest video frame interval | 33.331 / 34.922 ms |
| Audio underruns / I2S errors / SPI errors | 0 / 0 / 0 |
| CPU idle / verification throughput | 29.89% / 217 KB/s |
| LED counter before / after | 9,749 / 9,751 |
| LED updates across the 10.096 s measurement window | 2 (0.20/s) |

`LED STATUS` still showed `running=1 errors=0`. The two counted updates
include the command boundaries. The animation resumed after playback.
The local captures are `build/led-load-check.log` and `build/led-av-check.log`.

## LED task

The bench submitted LED transfers from the console loop, which stays inside
`ASSET PLAY` for the whole clip. [led_strip.c](../platform/cc35xx/led_strip.c)
now gives the SPI0 handle, aligned DMA buffer, counters and animation state
to a static FreeRTOS task named `led`. It runs one priority below media,
with a minimum of 1. The demo uses 7 for LEDs, 8 for media and 9 for audio.

AUTO and RUN wait on a one-entry request queue until the next 33 ms
deadline. Normal transfer time counts toward the period. If the next
deadline also passes, the task skips missed frames and waits a new period.
OFF and the static TEST pattern wait indefinitely for commands. The console
receives a copy of the reply and status through a second static queue. A
250 ms timeout returns `LED ERROR busy`. The pending command can still
complete. The console drains its reply before submitting another command.

[led_strip.h](../platform/cc35xx/led_strip.h) exposes three nonblocking
task-context inputs. A short critical section protects each update and
the per-frame snapshot. Rendering and SPI run outside it. The pure
[selector](../platform/cc35xx/led_fx.c) applies this order in AUTO.

1. `led_strip_ota(phase, permille)` takes priority while verifying, erasing
   or writing. Progress saturates at 1000. Passed and failed stay visible
   for 3 seconds after arrival, even if idle follows immediately.
2. `led_strip_ambient(rgb)` supplies a 0xRRGGBB color for 250 ms. Black
   is a valid sample. Each new sample renews the window.
3. `led_strip_fan(duty_pct)` supplies the fallback duty, capped at 100%.

Only tests publish inputs in LED1. The fan and OTA effects use the cyan
chase, and ambient fills all six pixels with the supplied color. LED2–LED4
will add producers and replace the corresponding `led_fx_*.c` effects.
A common brightness percentage scales every RGB channel after rendering.

## Build

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables "CC35_DEMO=1 CC35_FLASH_MB=16 VERSION=0.6.0.2"
```

The 16 MB demo targets W25Q12PW and defaults to `CC35_LED=1 CC35_XFLASH=0`.
Only use the resulting image in `build/mb16/0.6.0.2/` on the 16 MB layout.
Other presets default to `CC35_LED=0`. To opt in, set `CC35_LED=1 CC35_XFLASH=0`.
The strip uses the existing SysConfig SPI0 instance `CONFIG_SPI_XFLASH`.
The build rejects X1 flash, OTA lite and SDK LCD DMA when LEDs are enabled.
Disconnect the strip before switching to X1. The LEDs have no chip select
and see every flash command.

## Wire with power off

| Connection | Destination |
| --- | --- |
| Converter LV | Verified 1.8 V VIO2 reference near J11/J14 |
| Converter HV | Regulated 5 V strip supply |
| Ground | Common ground for LaunchPad, both converter sides and strip |
| BP.15 / GPIO29 | LV1 |
| HV1 | DIN of the first LED, following the arrows toward LED 6 |
| Strip +5 V | 5 V supply sized for the strip |

Keep the data wires short. Leave BP.7 (clock), BP.14 (input) and BP.18
(flash select) unconnected. Keep 3.3 V and 5 V off VIO2. Check the
[rail notes](hardware.md) and verify the converter's LV1 idle level with
the LaunchPad signal disconnected before connecting GPIO29. The seller
lists 1.8 V support but gives no timing specification.

GPIO19/BP.38 is the only 3.3 V SPI0 MOSI route. I2S uses it for BCK.
Other 3.3 V BCK routes conflict with the panel or console, or require
the [GPIO4 ADC buffer bypass](spi-pinmux.md#6-shortlist-2026-11-21-owner-moving-the-ec11qdec-to-vio2).
The 1.8 V route avoids board modifications.

## Console commands

Use uppercase commands at 4,000,000 baud, 8N1 (COM25 on LS420DOM).

| Command | Expected result |
| --- | --- |
| `LED AUTO` | `LED OK`, select effects automatically at about 30 frames/s (boot default) |
| `LED RUN` | `LED OK`, force the cyan chase regardless of inputs |
| `LED TEST` | `LED OK`, static red, green, blue, yellow, cyan, magenta from DIN |
| `LED OFF` | `LED OK`, one dark frame then a stable frame count |
| `LED BRIGHT <0-100>` | `LED OK`, scale the next animation frame or refresh TEST immediately. Default 25. Zero keeps animation timing active |
| `LED STATUS` | `LED running=1 frames=… errors=0 max_transfer_us=… mode=auto effect=fan bright=25 max_gap_us=…` |

`frames` counts successful SPI transfers including manual frames.
`max_gap_us` measures the longest interval between consecutive animated
frame completions on the RTC microsecond clock. AUTO and RUN reset that
measurement. `max_transfer_us` tracks time inside the SPI transfer,
including scheduling delays. Neither field measures CPU time.

A failed transfer increments `errors`, stops animation and closes the
handle. A synchronous failure prints `LED ERROR SPI0`. The next send
tries to reopen the bus. The strip provides no acknowledgment and can
retain its last colors after a failure.

## Board retest

1. Use the signed 16 MB demo with the strip wired as above and Wi-Fi
   joined. Load the five-second A/V clip into PSRAM with
   `python -B tools/packload.py <COM> build/demo-real-av.bin --dest psram`.
2. On the console issue `LED AUTO`, `SYS RESET`, then `LED STATUS`.
   Record the frame count and issue `ASSET PLAY v_real 2`.
3. About 0.5 s into playback, start the following verify-only transfer
   from another terminal with the board IP and a matching SIV file.
   ```text
   python -B tools/siv_push.py <ip> <siv> --verify --rate 250
   ```
4. Immediately after playback read `LED STATUS`, `SYS CPU` and
   `AUDIO STATUS`. Expect continuous motion, about 300 additional LED
   frames in 10 s, `max_gap_us` below about 70,000 and `errors=0`.
   Check that verification passes and all 300 video frames are presented
   with zero late frames, drops, audio underruns and SPI errors.
5. Repeat steps 2–4 with `LED OFF` in place of `LED AUTO`. Expect
   `running=0`, a stable frame count and the same playback and verification
   results. Compare the two idle percentages from `SYS CPU`.

## Signal check

The SDK sleeps the calling task on a DMA completion semaphore. TX channel
4 reads one aligned DMEM buffer. RX uses channel 5 and the SDK discard
buffer. The [SPI0 reset guard](software-limitations.md#15-spi0-reset-guard-for-the-second-spi-bus-x1)
also covers LCD reopen. The CPU prepares 144 symbols before each transfer.
There is no per-bit interrupt or frame-long interrupt mask.

Probe LV1 and HV1 with the strip connected during RUN. The target trace
is one mode 1 transfer at 80 MHz / 12, MSB first. The 256 zero bytes
at each end give 307.2 us low before and after the 144 GRB bits. Expect
172.8 us of pulses and 787.2 us total bus time per update.

| LED bit | SPI byte | High | Low |
| --- | --- | --- | --- |
| 0 | `0xC0` | 300 ns | 900 ns |
| 1 | `0xF8` | 750 ns | 450 ns |

Check for gaps between symbols on LV1. If LV1 looks correct but short
high pulses collapse at DIN, try shorter wiring or a fast push-pull
translator rated for 1.8 V input and 5 V output. An SPI or I2C label
alone gives no guarantee that the 300 ns pulses survive.

## Video ambient light

In AUTO, full-screen playback extends the top of the picture onto the
strip. Mount the DIN end on the left. LED 1 follows x=0–39, LED 2 follows
x=40–79 and so on through LED 6 at x=200–239. Each colour averages a
5×5 grid in rows 0–33. The shared LCD callback reads RGB565 in wire
order or, after the host16dmem swap, native order.

Both players pass six left-to-right `0xRRGGBB` values to
`led_strip_ambient(colors)` after every successful frame. A skipped top
band keeps the last six averages, even when the whole frame is skipped.
The first sample after expiry appears immediately. Changes blend over
100 ms, starting from the current colour if another cut arrives mid-fade.
The effect expands the channel range by about 12.5% where there is room
and treats a brightest channel below 16 as black. The common brightness
cap still applies. OTA takes priority. The fan effect resumes on the first
LED tick at least 250 ms after the last sample.

To check on the signed 16 MB demo with no OTA active, close the console
and load the local five-second test clips into PSRAM (replace COM25 as needed).

```powershell
python -B tools/assetpack.py testpack build/led4-av.bin --av
python -B tools/packload.py COM25 build/led4-av.bin --dest psram --console-baud 4000000
```

1. Reopen the console at 4,000,000 baud, 8N1. Use `LED TEST` to confirm
   red is on the left and magenta on the right. Set `LED BRIGHT 25`,
   then `LED AUTO` and record `LED STATUS`.
2. Run `ASSET PLAY av_motion 2` and `ASSET PLAY av_motion 2 noaudio`.
   Look for the same left-to-right colours following the upper edge in
   both runs, with smooth cuts. Expect 300 frames per run and no errors.
3. Run `ASSET PLAY av_sync 1`. The white flashes should give soft pulses.
   Between flashes the strip should stay dark for the held black frames,
   without coloured speckles or the fan pattern.
4. Wait 350 ms after playback and check `LED STATUS` for
   `mode=auto effect=fan`, an advancing frame count and `errors=0`.

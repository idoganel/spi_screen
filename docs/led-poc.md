# Six WS2812B LEDs on SPI0

This console bench leaves the LCD, fan, I2S and both buttons wired as in
[the product pinout](pinout.md). It exercises the LED transport independently
of the music and OTA screens. Host tests and firmware builds cannot verify
the converter's signal edges or actual CPU cost.

## Board results, 2026-12-18

**The strip sustained 29.93 updates/s under full-screen LVGL, I2S and Wi-Fi
load. During video playback the animation froze for the duration of the
clip.** The [scheduling fix](#proposed-video-fix) is pending.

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

## Proposed video fix

The console task calls `led_poc_poll()` once per iteration in
[main_app.c](../firmware/cc35xx/app/main_app.c). The same task processes
`ASSET PLAY` through [asset_player.c](../platform/cc35xx/asset_player.c).
It stays inside [av_player_play()](../platform/cc35xx/av_player.c) for
the entire clip. DMA can finish an existing transfer, but no code submits
the next LED frame until playback returns.

1. Move animation timing into a dedicated FreeRTOS task below the audio
   and video priorities. Wake it on a 33 ms cadence during RUN, skip
   missed periods and sleep while idle.
2. Make that task the sole owner of the SPI0 handle, DMA buffer and
   animation state in [led_poc.c](../platform/cc35xx/led_poc.c). Send
   RUN, TEST and OFF requests from the console through a queue. Preserve
   the existing DMA driver, SPI0 reset guard and transfer error handling.
3. Expose a synchronized status snapshot with the frame count, error
   count and longest interval between consecutive RUN frames. Measure
   that interval separately from `max_transfer_us`, which cannot detect
   time spent waiting for the next submission.

**Retest after the fix.** Load `build/demo-real-av.bin` into PSRAM, start
`LED RUN`, record `LED STATUS`, then issue `ASSET PLAY v_real 2`. Start
the same verify-only transfer about 0.5 s into playback. Read `LED STATUS`
again immediately afterward. Expect roughly 300 LED updates over ten
seconds and continuous visible motion. Check the longest LED interval for
pauses, all 300 video frames presented with zero late or dropped frames,
zero audio underruns or SPI errors, and successful verification. Repeat
with LEDs off to compare CPU idle time.

## Build

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables "CC35_FLASH_MB=16 VERSION=0.6.0.1 CC35_XFLASH=0 CC35_LED_POC=1"
```

This produces a signed W25Q12PW product build in `build/mb16/0.6.0.1/`.
Use it only on the 16 MB layout. The default build omits the driver.
The bench uses the existing SysConfig SPI0 instance named `CONFIG_SPI_XFLASH`.
It excludes the X1 flash driver, OTA lite and the SDK LCD DMA experiment.
Disconnect the strip before switching back to an X1 flash build. The LEDs
will see every flash command because they have no chip select.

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

## Bench procedure

Use the application console at 4,000,000 baud, 8N1 (COM25 on LS420DOM).
`python -B tools/console.py COM25 0.4 "LED STATUS"` uses this rate by
default. Commands are uppercase.
The driver opens SPI0 on the first send. Until then the strip may retain
its previous colors.

| Command | Expected result |
| --- | --- |
| `LED OFF` | `LED OK` and all six dark |
| `LED TEST` | `LED OK` and dim red, green, blue, yellow, cyan, magenta from DIN |
| `LED RUN` | `LED OK` and a moving cyan light, roughly 30 updates/s |
| `LED STATUS` | `LED running=1 frames=… errors=0 max_transfer_us=…` during RUN. Repeat to see frames advance |
| `LED OFF` | Motion stops, all dark. STATUS shows `running=0` and a stable frame count |

The console loop schedules RUN. Long synchronous commands can pause it.
A failed transfer stops RUN and increments errors. A manual failure prints
`LED ERROR SPI0`. The next send tries to reopen the bus. `LED OK` confirms
SDK completion only. WS2812B has no readback.

For a load comparison, run `AUDIO TONE 440 30000` at a comfortable volume
with the screen active. Use `LED OFF`, then `SYS RESET`, wait five seconds
and record `SYS CPU` and `AUDIO STATUS`. Repeat with `LED RUN` and the same
workload. Compare idle percentage, console task time and audio underruns.
Expect no new underruns, no LCD corruption and no LED errors. Check
`LED STATUS` before and after the window. Its maximum is elapsed time
inside the transfer including scheduling delays, not CPU time.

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

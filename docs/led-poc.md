# 16-LED WS2812B ring on SPI0

The 16 MB demo starts one chain of 16 LEDs around the 240×240 display
in AUTO at 25% brightness. Positions run clockwise from 12 o'clock as
seen from the front. [Calibrate the ring](#ring-mapping) before checking
the fan, update and video effects through the diffuser. The LCD, fan,
I2S and buttons keep the [product pinout](pinout.md).

The ring result comes first. The three dated results after it cover the
original six-LED strip.

## LED5 ring board result, 2026-12-19

Board #2X, 16-LED ring in the case, signed demo image `0.6.0.6`
(`8a10944`), installed over Wi-Fi. The programmer wrote slot 1, but
the board kept booting `0.6.0.5` from slot 2, which an earlier Wi-Fi
install had made primary. Fan as the look-now signal, owner watching the
ring.

| Step | Owner saw | Board |
| --- | --- | --- |
| `LED RING 0 CW`, `LED TEST` | red at 12, green next clockwise, blue at 3, rest dim white | default mapping correct: `CC35_LED_RING_TOP=0`, `CC35_LED_RING_CW=1` |
| `FAN 100`, `50`, `10`, `0`, `LED RUN` | worked | 0 errors, worst gap 34–65 ms |
| `v_real` with audio, twice | too plain to judge | 300 frames, 0 late, 0 underruns, A/V 0/24/26 ms |
| `ring_test` (below), twice | "looks great", no freeze during the video | 29.999 fps, 0 late, worst LED gap 67 ms |
| Verify `update-0.6.0.6.siv`, then a tampered file | worked | passed in 13.7 s; tampered rejected with `reason=tag` on chunk 1 |

`ring_test` is a 10 s 240×240 clip made for the ring: 6 s of a colour
wheel turning clockwise once every 3 s, then 4 s of a warm dot
running round the border, 15 px in, once every 2 s. It was generated with
numpy and ffmpeg (`build/ring-test.mp4`, git-ignored) and packed with
`tools/assetpack.py build build/ring-test.bin --video ring_test
build/ring-test.mp4 --seconds 10 --fps 30`. It was uploaded with
`tools/packpush.py`, which takes about 10 s against about 100 s over the
serial `packload.py`.

CPU cost of the ring, measured as for LED1 and LED2-LED4: `v_real` twice
with audio, verify-only `update-0.4.0.0.siv` at 250 KB/s, `SYS CPU` over the
10 s play. Three runs per column, mean (range):

| Measurement | `LED AUTO` | `LED OFF` | Six-LED strip, 2026-12-18 (AUTO / OFF) |
| --- | ---: | ---: | ---: |
| CPU idle | 29.91% (29.84–29.95) | 30.85% (30.53–31.09) | 29.70% / 30.35% |
| `led` task | 0.52% (0.51–0.52) | 0 | 0.43% / 0 |
| `lcd_console` (player and edge sampling) | 27.10% | 27.03% | 26.73% / 26.73% |
| Video decode avg | 9,073–9,116 µs | 9,055–9,079 µs | 9,131 / 9,113 µs |
| Late frames / underruns | 0 / 0 | 0 / 0 | 0 / 0 |

- The ring costs about 0.9 points of idle while it runs, against 0.65 for
  the strip. The `led` task accounts for 0.52 points (16 pixels to encode
  instead of 6). The rest is interrupts and task switches, which `SYS CPU`
  does not charge to a task.
- The edge sampling runs during every play, even with `LED OFF`, so the
  on/off columns cannot show it. Against the strip build, `lcd_console`
  rose about 0.35 points, which works out at about 115 µs a frame (LED5
  estimated 80 µs). That figure compares a single strip run with three
  ring runs from different days.
- In total the ring costs about 1.3 points against a build without LEDs,
  and nothing measurable in playback.

Not run on the ring: the green install fill and the amber erase. They
share the code paths checked on the strip on 2026-12-18.

Two stalls showed up that the ring did not cause ([TODO](TODO.md) items 3 and 4):

- The LEDs freeze for 2.6 s at the end of a 6.3 MB Wi-Fi pack upload,
  while the board checks the pack's CRC above the LED task's priority.
- `tools/wifi.py join` stalls everything for about 0.55 s once.

## LED1 board result, 2026-12-18

Board #2X (LS420DOM, W25Q12PW), signed demo image `0.6.0.2` (`b3b906c`),
`v_real` from PSRAM with 44.1 kHz audio, played twice, and a verify-only
transfer of `update-0.4.0.0.siv` at 250 KB/s started 0.5 s into the play.
The steps are in [Board retest](#board-retest). Fan output at 100% during the
run as the look-now signal.

| Measurement | `LED AUTO` | `LED OFF` |
| --- | ---: | ---: |
| LED frames during the play | 310 | 0 |
| LED errors | 0 | 0 |
| Video frames / late / dropped | 300 / 0 / 0 | 300 / 0 / 0 |
| Audio underruns / I2S errors | 0 / 0 | 0 / 0 |
| A/V offset min / avg / max | 0 / 24 / 26 ms | 0 / 24 / 26 ms |
| Video decode avg / max | 9,076 / 11,492 µs | 9,048 / 11,199 µs |
| CPU idle (`SYS CPU`) | 32.44% | 33.18% |
| `led` task CPU | 0.37% | 0 |
| `lcd_console` task CPU | 25.99% | 25.92% |
| Verification | passed, 219 KB/s | passed, 225 KB/s |

The LEDs cost about 0.7 points of idle time and change nothing measurable in
playback. The longest LED gap during the play stayed within one period. The
one longer gap, 58–76 ms, comes from `ASSET SRC psram`, which the console runs
at media priority before a play starts: `LED STATUS` after each command
showed 34 ms after `LED AUTO` and 58 ms right after `ASSET SRC psram`, with no
change from `LV PAUSE`, `LV RESUME`, `SYS RESET`, `SYS CPU` or `SYS MEM`.
It happens once, before the clip, so it was left alone.

## LED2-LED4 board result, 2026-12-18

Board #2X, signed demo image `0.6.0.4` (`2dfd5b5`) flashed over the
programmer, then `0.6.0.5` (same code) installed over Wi-Fi. `LED AUTO`,
25% brightness, `v_real` from PSRAM. A script polled `LED STATUS` every
0.3–0.5 s to log the active effect. `LED AUTO` clears `max_gap_us`, so each
gap below belongs to its own step. `errors=0` in every step.

| Step | Effect seen | Worst LED gap | Other results |
| --- | --- | ---: | --- |
| `FAN 100`, `50`, `10`, `0`, 6–8 s each | `fan` | 38 ms | |
| `ASSET PLAY v_real 1` (with audio) | `ambient` at the end, `fan` 0.1 s later | | 150 frames, 0 late / dropped / underruns, A/V 0/24/25 ms, frame gap max 34.9 ms |
| `ASSET PLAY v_real 1 noaudio` | `ambient` at the end, `fan` 0.3 s later | | 150 frames, 29.999 fps, 0 late, frame gap max 33.7 ms |
| Verify `update-0.6.0.0.siv`, 4.75 MB at 248 KB/s | `ota`, result held about 3 s | 35 ms | passed, 0 stalls |
| Verify the tampered copy | `ota` (red) for 3 s, then `fan` | | `reason=tag` on the first 4 KiB chunk |
| Install `update-0.6.0.0.siv` over `0.6.0.4` | `ota` (red) | 44 ms | refused at once, `reason=downgrade` |
| Install `update-0.6.0.5-tampered-late.siv` | `ota` for 5.4 s, then `fan` | 51 ms | HTTP 422, old image kept |
| Install `update-0.6.0.5.siv`, 1.77 MB | `ota` for 14 s, held 3 s, then `fan` | 51 ms | staged; reboot, accept, reboot: runs `0.6.0.5` |
| `POST /ota/erase` with a staged image | `ota` (red) | 45 ms | HTTP 409 `reboot_pending`, nothing erased |
| `POST /ota/erase` of the old slot | `ota` (amber) for 8.4 s | **392 ms** | `ms_erase=8361` |

The console runs a clip itself, so `LED STATUS` answers only after
`ASSET OK`. The `ambient` reading there is the last 250 ms of the clip. The
colours during the clip are a visual check.

The slot was already blank before both installs, so neither install erased
first. A real erase is the one step where the LEDs slow down. The SDK masks
interrupts for each 4 KiB erase ([chip-limits #8](chip-limits.md)), and
FreeRTOS loses the ticks that fall in that window. Anything timed in ticks
then runs about 12× slower ([demo Q&A, section 5](demo-qa.md)): the LED's
33 ms period stretched to 392 ms. The amber breathing therefore steps at
about 2–3 updates/s during the erase, like the interface animations. A
tick-independent wake (an RTC-based tick) would be needed to fix it, not an
LED change.

CPU cost with all three effects, measured the same way as LED1 (`v_real`
twice with audio, verify-only `update-0.4.0.0.siv` at 250 KB/s, image
`0.6.0.5`):

| Measurement | `LED AUTO` | `LED OFF` |
| --- | ---: | ---: |
| CPU idle (`SYS CPU`) | 29.70% | 30.35% |
| `led` task CPU | 0.43% | 0 |
| `lcd_console` task CPU (plays the clip, samples ambient) | 26.73% | 26.73% |
| Video decode avg / max | 9,131 / 11,489 µs | 9,113 / 11,999 µs |
| Video frames / late / underruns | 300 / 0 / 0 | 300 / 0 / 0 |

The effects cost 0.65 points of idle, about the same as LED1's chase (0.74).
The ambient sampling (150 pixel reads a frame) does not show in the player
task. Both columns idle about 2.7 points lower than the LED1 run, with or
without LEDs, which points to the Wi-Fi conditions (11–16 receive stalls in
the update check), not to the LEDs.

Visual check of the colours (fan heat, ambient following the video, blue,
green, red and amber) is the owner's.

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
2. `led_strip_ambient(colors)` supplies 16 clockwise 0xRRGGBB colours for
   250 ms. A single colour broadcasts to the entire ring. Black is valid.
   Each new sample renews the window.
3. `led_strip_fan(duty_pct)` supplies the fallback duty, capped at 100%.

A common brightness percentage scales every RGB channel after rendering.
The wire encoder alone translates ring positions to physical chain indices.
RUN overrides AUTO with one soft cyan dot travelling clockwise every 2 s.

## Build

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables "CC35_DEMO=1 CC35_FLASH_MB=16 VERSION=0.6.0.6"
```

The 16 MB demo targets W25Q12PW and defaults to `CC35_LED=1 CC35_XFLASH=0`.
Only use the resulting image in `build/mb16/0.6.0.6/` on the 16 MB layout.
Other presets default to `CC35_LED=0`. To opt in, set `CC35_LED=1 CC35_XFLASH=0`.
The ring uses the existing SysConfig SPI0 instance `CONFIG_SPI_XFLASH`.
The build rejects X1 flash, OTA lite and SDK LCD DMA when LEDs are enabled.
Disconnect the ring before switching to X1. The LEDs have no chip select
and see every flash command.

The unsigned 16 MB demo links below used the same 62,358-byte short
test pack and version `0.6.0.6`. The LED buffer stays in DMEM and the
task stack stays at 2,048 bytes. Sizes from `tools/memmap.py` are in bytes.

| Region | Six LEDs used | Ring used | Change | Ring free |
| --- | ---: | ---: | ---: | ---: |
| Main flash | 1,756,388 | 1,757,184 | +796 | 4,987,904 |
| DMEM | 492,565 | 492,805 | +240 | 27,947 |
| DTCM | 54,577 | 54,653 | +76 | 10,882 |

## Wire with power off

| Connection | Destination |
| --- | --- |
| Converter LV | Verified 1.8 V VIO2 reference near J11/J14 |
| Converter HV | Regulated 5 V ring supply |
| Ground | Common ground for LaunchPad, both converter sides and ring |
| BP.15 / GPIO29 | LV1 |
| HV1 | DIN of chain index 0. Follow the arrows through index 15 and leave the last DOUT open |
| Ring +5 V | Regulated 5 V supply sized for all 16 LEDs |

Assuming 60 mA per LED at full white (20 mA per channel), the ring draws
up to about **240 mA** on average at the default 25% cap or **960 mA**
at `LED BRIGHT 100`. Allow for full-current PWM peaks, controller idle
current and supply margin. These are LED estimates, excluding the board.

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
| `LED RUN` | `LED OK`, force one clockwise cyan dot, 2 s per turn |
| `LED TEST` | `LED OK`, red at 12, green one step clockwise, blue at 3, the rest dim white |
| `LED RING <0-15> <CW\|CCW>` | `LED OK`, set the top index and chain direction until reset. TEST refreshes immediately |
| `LED OFF` | `LED OK`, one dark frame then a stable frame count |
| `LED BRIGHT <0-100>` | `LED OK`, scale the next animation frame or refresh TEST immediately. Default 25. Zero keeps animation timing active |
| `LED STATUS` | `LED running=1 frames=… errors=0 max_transfer_us=… mode=auto effect=fan bright=25 max_gap_us=… top=0 cw=1` |

`frames` counts successful SPI transfers including manual frames.
`max_gap_us` measures the longest interval between consecutive animated
frame completions on the RTC microsecond clock. AUTO and RUN reset that
measurement. `max_transfer_us` tracks time inside the SPI transfer,
including scheduling delays. Neither field measures CPU time.

A failed transfer increments `errors`, stops animation and closes the
handle. A synchronous failure prints `LED ERROR SPI0`. The next send
tries to reopen the bus. The ring provides no acknowledgment and can
retain its last colors after a failure.

## Ring mapping

1. Face the display. Send `LED BRIGHT 25`, `LED RING 0 CW`, then `LED TEST`.
   Red now marks chain index 0 and green marks index 1.
2. If green is clockwise from red, use `CW` (`CC35_LED_RING_CW=1`).
   Otherwise use `CCW` (`CC35_LED_RING_CW=0`). Count **steps** from red
   toward green until you reach 12 o'clock, starting with red as zero.
   That count is `CC35_LED_RING_TOP`.
3. Send `LED RING <count> <direction>`, for example `LED RING 5 CCW`.
   Red should now be at 12, green one step clockwise and blue at 3.
   The other 13 LEDs glow dim white. Check `LED STATUS` for `top=5 cw=0`
   in this example, then try `LED RUN` and return to `LED AUTO`.
4. Reset restores the build settings (defaults `top=0 cw=1`). For a fixed
   mount, add both settings to the make variables, for example
   `CC35_LED_RING_TOP=5 CC35_LED_RING_CW=0`.

## Board retest

1. Use the signed 16 MB demo with the ring wired and mapped as above and Wi-Fi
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
also covers LCD reopen. The CPU prepares 384 symbols before each transfer.
There is no per-bit interrupt or frame-long interrupt mask.

Probe LV1 and HV1 with the ring connected during RUN. The target trace
is one mode 1 transfer at 80 MHz / 12, MSB first. The 256 zero bytes
at each end give 307.2 µs low before and after the 384 GRB bits. Expect
460.8 µs of pulses and **1,075.2 µs** total bus time at 6.67 MHz.
The 896-byte transfer (2 × 256 + 16 × 24) fits one 16,383-byte SDK DMA job.

| LED bit | SPI byte | High | Low |
| --- | --- | --- | --- |
| 0 | `0xC0` | 300 ns | 900 ns |
| 1 | `0xF8` | 750 ns | 450 ns |

Check for gaps between symbols on LV1. If LV1 looks correct but short
high pulses collapse at DIN, try shorter wiring or a fast push-pull
translator rated for 1.8 V input and 5 V output. An SPI or I2C label
alone gives no guarantee that the 300 ns pulses survive.

## Update progress

In AUTO, [the OTA worker](../platform/cc35xx/ota/ota_verify.c) calls
`led_strip_ota(phase, permille)` on phase changes and at most four times
per second for progress. The fill tracks received HTTP body bytes divided
by Content-Length, scaled to 0–1000. It includes the header and tags.
Only the result indicates whether the board accepted the complete file.

| Input | What to look for through the diffuser |
| --- | --- |
| Verifying | Blue fills clockwise from 12 o'clock. The leading LED fades in with fractional coverage. At 40%, six LEDs are covered and the next has 40% coverage. A soft highlight circles the filled arc every 2 s. |
| Erasing | The entire ring breathes amber about once per second during slot preparation, standalone erase or cleanup. The tick can slow during flash erase. There is no byte count. |
| Writing | Green fills clockwise like blue, starting after the first successful install chunk. |
| Passed | A verified file or staged image gives one green pulse across the ring over 1 s, then steady green for 2 s. |
| Failed | The entire ring flashes red three times, each 200 ms on and 200 ms off, then stays red for 1.8 s. |
| Idle | A successful standalone erase returns to ambient or fan immediately. A pass or failure stays visible for 3 s even if idle follows. |

For a board check, use the signed 16 MB demo, Wi-Fi joined, and a newer
matching demo update and its tampered copy from
[`build-16mb-demo.ps1`](../scripts/build-16mb-demo.ps1). Start outside
a trial with no reboot pending. Allow 3 s between transfers. The last
two steps erase and program the inactive slot.

1. Send `LED AUTO` and `LED BRIGHT 25` on the console. During a transfer
   check `LED STATUS` for `mode=auto effect=ota` and `errors=0`.
2. Run `python -B tools/siv_push.py <ip> <good.siv> --verify --rate 100`.
   Expect blue progress, `"ok":true`, the green pulse, then normal AUTO.
3. Repeat with `<tampered.siv>`. Expect HTTP 422, `"reason":"tag"` and
   the red sequence. A bad first chunk can fail before blue is visible.
4. Run `python -B tools/siv_push.py <ip> --erase`. Expect amber until
   `"erased":true`, then normal AUTO. A READY slot can finish within one frame.
5. Run `python -B tools/siv_push.py <ip> <good.siv> --install --rate 100`.
   Expect green progress, `"staged":true` and the green pulse. To see amber
   during install, skip step 4 with an inactive slot that needs cleaning.
   Staging leaves a reboot pending.

## Fan heat

In AUTO, the ring follows the last commanded PWM duty whenever OTA and
ambient light are inactive. The fan publishes 0% at initialization and
updates the ring on successful console or UI changes. The effect works
with the fan unplugged because it uses duty, independent of tachometer RPM.

| Duty | Colour at the crest | Motion |
| --- | --- | --- |
| 0% | Cyan | All 16 breathe together once every 4 s |
| 1% | Cyan | One clockwise turn every 3.33 s |
| 50% | White | One clockwise turn every 0.88 s |
| 100% | Orange | One clockwise turn every 0.50 s |

Two broad, opposite lobes rotate together. Each position sees two crests
per turn. Even the dimmest part stays lit. The colours blend between the
stops above and the speed rises linearly with duty. Each new duty eases
from the current colour and speed over 0.5 s, including a change made
during a fade. The LED task keeps the rotation phase across changes.

1. Boot the signed 16 MB demo with the ring wired and mapped as above. With playback
   and updates idle, send `LED AUTO`, `LED BRIGHT 25` and `LED STATUS`.
   Expect `LED OK` for both settings and `mode=auto effect=fan bright=25`.
2. Send `FAN 0`, `FAN 1`, `FAN 50`, then `FAN 100` at least five seconds
   apart. Check each `FAN OK duty=…%` reply and compare the glow behind
   the diffuser with the table. Watch for smooth movement without a flash
   or a restart at 12 o'clock on speed changes.
3. Send `FAN 0` again. Expect the lobes to fade back into a uniform cyan
   breath. Check `LED STATUS` again for increasing `frames` and `errors=0`.

## Video ambient light

In AUTO, each LED follows the screen edge where a ray from the centre
through its position meets the square. Positions 0, 4, 8 and 12 face the
top, right, bottom and left midpoints. Positions 2, 6, 10 and 14 face
the corners. The other rays meet an edge about 50 px from its midpoint.
Each colour averages a precomputed 4×4 grid just inside the edge, 32 px
along by 20 px deep, or 20×20 px at a corner.

The shared LCD send callback samples RGB565 in wire or native order.
Band 0 supplies the top and band 6 the bottom, ending at row 237.
The last two rows in band 7 are unused. Each side patch crossing bands
1/2 or 4/5 keeps separate channel sums for its two halves. Band 3 covers
the side midpoints. A skipped band keeps its last contribution.
Both players publish 16 clockwise `0xRRGGBB` values after every successful
frame, even when all bands were skipped.

Estimated sampling time for a full frame is about **80 µs at 160 MHz**.
The TI Clang `-Oz` pixel loop has 14 instructions including two byte loads.
Allowing 22 cycles per pixel × 256 pixels, 22 per band/grid check × 112,
14 per sampled row × 64, 160 per grid contribution × 20 and 60 per band
× 8 gives about 12,700 cycles. This estimate excludes preemption, cold
cache misses and the existing once-per-frame publication. Board timing is pending.

The first sample after expiry appears immediately. Changes blend over
100 ms, starting from the current colour if another cut arrives mid-fade.
The effect expands the channel range by about 12.5% where there is room
and treats a brightest channel below 16 as black. The common brightness
cap still applies. OTA takes priority. The fan effect resumes on the first
LED tick at least 250 ms after the last sample.

To check on the signed 16 MB demo with no OTA active, close the console
and load the local five-second test clips into PSRAM (replace COM25 as needed).

```powershell
python -B tools/assetpack.py testpack build/led5-av.bin --av
python -B tools/packload.py COM25 build/led5-av.bin --dest psram --console-baud 4000000
```

1. Reopen the console at 4,000,000 baud, 8N1. Check the
   [ring mapping](#ring-mapping), set `LED BRIGHT 25`, then `LED AUTO`
   and record `LED STATUS`.
2. Run `ASSET PLAY av_motion 2` and `ASSET PLAY av_motion 2 noaudio`.
   Look for colours following all four sides and corners in both runs,
   with smooth cuts. Expect 300 frames per run and no errors.
3. Run `ASSET PLAY av_sync 1`. The white flashes should give soft pulses.
   Between flashes the ring should stay dark for the held black frames,
   without coloured speckles or the fan pattern.
4. Wait 350 ms after playback and check `LED STATUS` for
   `mode=auto effect=fan`, an advancing frame count and `errors=0`.

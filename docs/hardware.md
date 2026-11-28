# Board #2X and the 240x240 panel

## External flash (X1)

SPI0 configuration **b1** in [spi-pinmux.md](spi-pinmux.md) is a separate
bus from the LCD. Only a **1.8 V** NOR may connect directly. VIO2 (J11) and
VDDSF stay at 1.8 V; the owner must find and meter the 1.8 V supply near
J11/J14 before wiring. Do not connect a 3.3 V IS25LP breakout without a
level shifter. No existing LCD, UART, audio or encoder pin moves.

The owner has two 1.8 V Winbond parts: **W25Q12PWSSIM** first (8-pin SOIC
208-mil, 16 MiB), then **W25Q256JWFIM** (16-pin SOIC 300-mil, 32 MiB).
The two packages have different pinouts:

| Signal | W25Q12PW SOIC-8 pin | W25Q256JW SOIC-16 pin | CC35 GPIO | BoosterPack | IOSEL |
|---|---|---|---|---|---|
| /CS, software GPIO | 1 | 7 | 26 | BP.18 | GPIO |
| DO / IO1 / POCI / MISO | 2 | 8 | 28 | BP.14 | 4 |
| /WP / IO2 | 3 | 9 | 10 kOhm to 1.8 V | — | — |
| GND | 4 | 10 | — | BP.20 / BP.22 | — |
| DI / IO0 / PICO / MOSI | 5 | 15 | 29 | BP.15 | 4 |
| CLK | 6 | 16 | 27 | BP.7 | 4 |
| /HOLD or /RESET / IO3 | 7 | 1 | 10 kOhm to 1.8 V | — | — |
| VCC, **1.8 V only** | 8 | 2 | — | metered 1.8 V rail near J11/J14 | — |
| /RESET (dedicated) | — | 3 | leave open or tie to VCC (internal pull-up) | — | — |
| NC | — | 4, 5, 6, 11-14 | — | — | — |

Place 100 nF at VCC. Both "M" ordering options ship with **QE=0**, so /WP
and /HOLD are live inputs: the pull-ups are required, not optional.

Datasheet facts the driver relies on (W25Q12PW Rev C 2024-03-14,
W25Q256JW 2021-03-10):

| | W25Q12PWSSIM | W25Q256JWFIM |
|---|---|---|
| JEDEC ID (9Fh) | `EF8018` (the -IQ part is `EF6018`) | `EF8019` (the -IQ part is `EF6019`) |
| Supply | 1.65-1.95 V | 1.7-1.95 V |
| Power-up address mode | 3-byte only | 3-byte (ADP=0 factory default), Extended Address Register cleared to 0 |
| Reachable by X1 | all 16 MiB | first 16 MiB (`limited=1`); X1 never writes the Extended Address Register |
| Page program / 4 KB / 64 KB / chip erase (typ-max) | 0.12-1.5 ms / 30-400 ms / 120-1,000 ms / 10-100 s | 0.8-5 ms / 50-400 ms / 200-2,000 ms / 90-400 s |
| X1 busy-wait limit (page / 4 KB / 64 KB) | 10 ms / 750 ms / 4 s: above both parts' maxima | same |

`XF INFO` will print the name `W25Q128JW` for `EF8018`: the W25Q12PW-IM
shares that ID, and the name is cosmetic (geometry comes from SFDP). Using
the upper 16 MiB of the W25Q256JW needs 4-byte opcodes or the Extended
Address Register, which belongs in a later task.

SysConfig uses Three Pin SPI0, GPIO CS initially high, DMA TX=4
and RX=5. LCD keeps 0/1, UART 2/3, Wi-Fi HIF 11. Generated pin and DMA
tables were inspected offline; no electrical or timing result is claimed.

**X2 uses this flash as the asset store.** The whole usable range (16 MiB minus one
4 KiB sector) belongs to the store: sector 0 holds its envelope, the pack starts at
`0x1000` ([assets.md](assets.md#x2-external-flash-packs-uart-upload-and-streaming-playback)).
`XF ERASE` and `XF TEST` are still raw, destructive X1 commands: run them over the store
and the pack is damaged (`XF TEST 0 ...` erases the envelope, so the store becomes
invalid; an erase above `0x1000` is only noticed by `ASSET VERIFY` or a bad frame). The
streaming ring that reads it lives in PSRAM, so PSRAM gives up 1 MiB of pack capacity.

`XF BENCH` uses the single 4096-byte xflash bounce buffer in DMEM and CPU-copies
into **0x60000000..0x60000fff**, the linker-reserved boot scratch page.
No runtime owner uses this page; the boot chain uses it only before the
application starts. It is below P1's retained header at 0x60001000 and pack
at 0x60001040, and does not overlap the Wi-Fi heap. No host DMA pointer may
refer to PSRAM. Benchmark scratch is intentionally disposable on reset.

F1 builds for LP-EM-CC35X1ET board **#2X**, XDS110 **LS4205DO**,
IS25WJ032F 4 MiB external flash, and the ET die with 8 MiB stacked PSRAM.
The board is activated with TI's SDK example key, so images must be signed.
The image retains the proven `CC35_HAVE_PSRAM=1` / `STACKED_PSRAM_AP_8M`
configuration, although the application allocates nothing in PSRAM.
No documented ET-without-PSRAM boot result was found in the required references.
The old non-ET board previously called #1 used the same serial; its NO_PSRAM
configuration does not establish an ET result.

Sources: read-only [doom_cc35 hardware §1](../../../doom_cc35/docs/hardware.md#1-boards),
[LCD wiring §5.2](../../../doom_cc35/docs/hardware.md#52-lcd-st7789-on-spi1),
and [firmware build/signing](../../../doom_cc35/docs/firmware.md#build-and-sign-offline).
These relative links resolve from this worktree to the sibling reference repo.

| Signal | GPIO | BoosterPack | Configuration |
|---|---:|---:|---|
| SPI1 SCLK | 14 | 8 | mode 0, requested 40 MHz |
| SPI1 MOSI | 13 | 13 | MSB first |
| SPI1 CS | 12 | 12 | active low, continuous hardware CS |
| LCD DC | 15 | 11 | GPIO output |
| SPI1 MISO | 33 | 9 | unused input; leave unconnected |
| LCD RES | 11 | 6 | GPIO output |
| VCC / BLK | 3V3 | 1 | backlight always on |
| GND | GND | 20 | common ground |
| UART1 TX / RX | 5 / 6 | XDS110 | COM17, 115200, 8N1 |

GPIO33 belongs to the ET's 1.8 V VIO2 bank. Do not connect a panel output
or 3.3 V signal there. The SDK requires a MISO pin; moving it to GPIO33
frees GPIO15 for DC. Reset uses GPIO11/BP.6 to free GPIO18 for fan PWM.
Set the UART jumpers toward XDS110. Keep the board's
PSRAM/VIO2 supply configuration at the proven ET settings.

SPI uses host DMA TX/RX channels **0/1**, UART **2/3**; channel 11 stays unused
([reference chip-limit #6](../../../doom_cc35/docs/chip-limits.md)).

The panel is 240x240 but its controller RAM is 240x320. Defaults are MADCTL
`00`, inversion on, X/Y offset `0/0`. MY rotations require Y offset 80;
MV+MY rotations require X offset 80. Runtime controls are in
[firmware.md](firmware.md); orientation/color defaults still need this panel's
board confirmation.

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -Clean
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -DryRun
# Claude/owner only, after reviewing the image:
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -Serial LS4205DO
```

The F1 implementation session did not access hardware, COM ports, or a probe.
Flashing this minimal layout replaces the prior application and boot layout;
it is not a preservation procedure for the reference project's stored data.

## F3 knob and buttons

The two LaunchPad buttons need no external wiring. SysConfig configures them
as inputs with pull-downs: **pressed = high**, released = low.

| Input | GPIO | BoosterPack | Action |
|---|---:|---:|---|
| BTN-1 (NAV) | 2 | 19 | Typed events (`CC35_INPUT_BTN_EVENTS=1`, default): short release <600 ms = NAV SHORT; 600 ms hold = NAV LONG fired while still held, release then silent |
| BTN-2 (FUNC) | 36 | 40 | Same, FUNC SHORT / FUNC LONG. GPIO36 is VIO1 3.3 V (spi-pinmux.md). With `CC35_INPUT_BTN_EVENTS=0`: stand-in encoder (BTN-1 +1, BTN-2 -1, hold = click) |

Console: `INPUT NAV|FUNC SHORT|LONG` pushes the same typed events as a physical press.
| EC11 A / PHA | 10 | 5 | GPT1 channel 0; internal pull-up |
| EC11 B / PHB | 11 | 6 | GPT1 channel 1; internal pull-up |
| EC11 common | GND | 20 | Common for the two phase contacts |
| EC11 push | — | disconnected | A5 disables optional push; BP.4 is DAC DIN |

The EC11 wiring above is historical. The product uses GPIO10 and GPT1 for fan
tach and GPIO11 for LCD reset. Follow the shunt-removal instructions in
[doom hardware-mods](../../../doom_cc35/docs/hardware-mods.md). GPT1 uses
IOSEL 9, not the contradictory summary-table value 10 (reference chip-limit #14).
GPIO17/BP.4 is now I2S SD1 and must not also connect to the push switch.
Leave GPIO0/BP.2 out of this wiring: it is not connected by default and shares
the slow-clock pad. The reference's newer push plan supersedes its older GPIO0
proposal. A5 takes the permitted drop-push alternative instead of moving push
to that NC/slow-clock pad. Rotation, on-board buttons and console click remain.

## Delta EFC0812DB fan

| Fan signal | LaunchPad connection | Function |
|---|---|---|
| PWM | BP.3 / GPIO18, VIO1 3.3 V | GPT0 channel 2, nominal 25 kHz |
| Tach | BP.5 / GPIO10, VIO1 3.3 V | Falling-edge GPIO interrupt, timestamped at 125 kHz, two pulses/rev |
| GND | LaunchPad GND and supply return | Common ground |
| Power | Separate 12 V supply | Fan power |

Power the fan from its own **12 V supply** with **common ground**. Pull tach
up to **3.3 V only** at the VIO1 input, **never to 12 V**. BP.5 is shared
with I2C1 SDA and connects to the on-board sensors through J18. A fitted
J18 shunt can load the tach line. Remove it while the fan is connected.
LCD RES now uses BP.6 / GPIO11.
[Pin routing](spi-pinmux.md)

**Board bring-up, 2026-11-27 (#2X).** Without the common ground the fan
ignored PWM and the tach pad stayed high with short glitches (low in about
80 of 500,000 reads). The glitch edges came mostly from PWM crosstalk: more
at 50–75% duty, where the PWM toggles, than at 0% or 100%. With ground
connected and J18 removed, the pad shows a clean square wave (53% low), and
0% duty stops the fan. The GPT1 period capture
(`PER_PULSE_WIDTH_MEAS`, channel 0, IOSEL 9) still never set `RIS.C0CC`, so
the tach now uses a GPIO falling-edge interrupt with `TimestampP` stamps
instead.

**Glitch edges.** The first benchmark matrix had RPM spikes about 10% high
in roughly one 10 Hz sample in ten, in every scenario including the idle
fan screen. The fan's inertia rules out real speed changes that fast, so
the tach line carries occasional extra falling edges. The first fix
rejected edges sooner than 3/4 of the current period. It **locked at 1/3
speed** after a spin-up from stop: the fan accelerated faster than the
gate assumed, real edges were rejected, and the gate never recovered. The
current method keeps no state between readings:

- The interrupt stores the last 17 edge stamps (16 intervals, 8 revolutions).
- A reading takes the median interval. One glitch splits one interval in
  two, which moves the median by at most one rank.
- `round(span / median)` gives the true interval count, and RPM uses that
  count over the exact span. A glitch changes the number of intervals, not
  the span, so it cannot inflate the RPM.
- `FAN STATUS glitches=` shows the extra edges in the current window.

**Doubled reading under load (PS1, 2026-11-28).** On the demo image with the
LVGL demos running, `FAN 56` read about 2,960 RPM on the fan screen but 5,912-5,933
(exactly 2x, `glitches=0`) on the widgets and benchmark scenes. When every period
carries one extra falling edge, all intervals are split evenly and the median-span
method above cannot see it: it rejects a *minority* of extra edges, not a majority.
The owner traced it to the logic-analyzer probe injecting noise on the tach line;
with the probe removed the reading is clean, so no firmware change was made.
If it comes back on a real build, the planned fix is a pulse-width filter: take
both edges (the SDK GPIO driver has no both-edges mode, so re-arm the opposite
edge in the interrupt and read the pad level back) and commit a falling edge only
when the line stayed low for at least 500 us (a real low half-period at 6,000 RPM
is about 2.5 ms; a bounce on the rising edge is microseconds). It needs about
250 B of flash, which the default product does not have (headroom 224 B above the
64 KiB floor). Hardware hint: an RC filter at the MCU pin (about 1 kohm in series
and 10 nF to ground) and the tach wire routed away from the SPI lines and the PWM
output.

Results after the change, from a 0% start:

| Duty | Interrupt RPM | Polled-edge RPM | Ratio | 10 s at fixed duty, min / avg / max |
|---|---|---|---|---|
| 30% | 1,408 | 1,409 | 0.999 | — |
| 60% | 3,162 | 3,148 | 1.004 | 3,112 / 3,138 / 3,162 |
| 100% | 4,831 | 4,859 | 0.994 | 4,820 / 4,850 / 4,887 |

Both sources use PPR 2, so a wrong PPR would cancel in the ratio. Check
the absolute RPM against the fan's rated speed or an optical tachometer.
If the fan stops responding or `FAN CHECK` shows `edges=0`, check the fan's
12 V supply first. On 2026-11-27 the adapter had failed.

- `FAN <0..100>` sets the duty. `FAN STATUS` shows the commanded duty, the
  edge period in 125 kHz ticks, RPM, timeouts and `glitches`.
  `pulse_ticks` is always 0.
- Any number of readers (console, 10 Hz sampler) can read without biasing
  each other. A 250 ms gap with no edge reports 0 RPM, counts a timeout and
  clears the ring, so a restart isn't averaged with stale stamps. A speed
  needs at least 4 intervals, so the first reading after a start lags by a
  few edges.
- `FAN STATS` reports the 10 Hz window. `FAN STATS RESET` and `SYS RESET`
  open a new window.
- `FAN DIAG` shows pad transitions and the (unused) GPT1 registers.
  `FAN PULLUP 0|1` toggles the internal pull-up for bring-up. Both need
  `CC35_FAN_DIAG=1` since FS1 (2026-11-28): they cost about 460 B, and the
  default product had no room left before the 16 MB flash.
- `FAN CHECK [ms]` polls falling edges for 1,000 ms by default (100–5,000 ms).
  `ratio` is interrupt RPM divided by polled RPM and should be near 1.0. Both
  sources now use the same 125 kHz clock, so the ratio checks for missed or
  extra edges, not the GPT clock. Zero pad edges give `ratio=na`.
  `pwm_hz` and `gpt_hz` still come from the assumed GPT clock (CPU/2). The fan
  follows the duty, but a scope on GPIO18 at 50% is still needed to confirm
  25 kHz.

**Live fan screen (FS1).** The boot screen is the `live` profile (`LV DEMO live`).
The big number is the measured RPM (0 when the tach times out), the caption reads
`RPM  PWM <n>%`, and the temperature shows `--.- C` because there is no sensor. The
LVGL task reads `fan_status()` at 4 Hz and pushes RPM and duty into the UI; the
icon turns in proportion to the smoothed RPM (4,900 RPM = the 100% icon speed).
The driver owns the duty. The screen calls `fan_set_duty()` (through a platform
callback) only when the user changes the speed with the knob, the buttons or
`INPUT`; a duty set by `FAN <n>` or another tool shows up on the screen within
250 ms, and displaying a value never writes the duty back. Heat and mode are
screen-only setpoints. In the `app` scene the same feed fills the RPM label.

## A5 I2S audio

| WeAct PCM5100A module | GPIO | BoosterPack | Notes |
|---|---:|---|---|
| BCK | 19 | BP.38 | I2S bit clock, 64 BCK/stereo sample frame |
| LRCK | 16 | BP.37 | I2S word clock, 22050 or 44100 Hz |
| DIN | 17 | BP.4 | SD1 output; SD0 disabled; encoder push disconnected |
| MC / MCLK | GND | BP.22 | DAC uses its BCK PLL |
| SD | — | unconnected | Owner's module configuration |
| VIN | — | **5 V, BP.21** | Reference module gives static at 3.3 V |
| GND | — | BP.22 | Common ground |

I2SWFF3 uses private pointer DMA, no host channel. SPI=0/1, UART=2/3 and
Wi-Fi=11 stay as above. True I2S, PCM16 with 16 padding bits per word gives
32-bit slots. See [audio.md](audio.md) for exact commands, ownership, recovery
and board tests. 22.05 kHz DAC PLL lock is unverified; use 44.1 kHz clips for
comparison. Wire while powered down; speaker outputs are bridged, not GND.

Use a bare-contact EC11 (common to GND); do not power a module with 5 V
pull-ups. Optional push may be left disconnected: it reads released. All these
signals are in VIO1; keep the ET's VIO2/PSRAM supply and LCD wiring as above.
Four phase transitions produce one detent. If rotation feels reversed, swap
A/B while unpowered. Filter efficacy, detents and polarity still need board
confirmation; the driver does not claim to detect a disconnected encoder.

## Panel: Adafruit 1.54" 240x240 ST7789 (product 3787) — verified 2026-11-18

Breakout silkscreen (left to right on the header): `Lite CCS D/C RST TCS SI SO SCK Gnd 3v3 Vin`.
It has its own 3.3 V LDO and a 3/5 V level shifter.

| Breakout pin | LaunchPad | CC35 GPIO | Notes |
|---|---|---|---|
| Vin | BP.1 (3V3) | — | |
| Gnd | BP.20 | — | |
| SCK | BP.8 | GPIO14 | spi1_clk |
| SI | BP.13 | GPIO13 | spi1_mosi |
| TCS | BP.12 | GPIO12 | spi1_cs1 |
| D/C | BP.11 | GPIO15 | |
| RST | BP.6 | GPIO11 | GPIO18 now drives fan PWM |
| Lite | not connected | — | pulled high on the breakout: backlight on (H1: PWM later) |
| SO (MISO) | **not connected** | — | 3.3 V output; the firmware's POCI is GPIO33 on the 1.8 V VIO2 bank |
| CCS (SD CS), 3v3 (LDO out) | not connected | — | |

Panel settings confirmed with `LCD TEST` on board #2X: MADCTL `0x00`,
inversion ON, offsets 0/0, SPI mode 0 at 40 MHz (the firmware defaults).
Colour bars red/green/blue/white/black and border correct; fan UI upright.
Phone photos make the dark UI look washed out; the panel itself is fine.

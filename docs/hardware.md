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
| Tach | BP.5 / GPIO10, VIO1 3.3 V | GPT1 channel 0, falling-edge period capture, configured for two pulses/rev |
| GND | LaunchPad GND and supply return | Common ground |
| Power | Separate 12 V supply | Fan power |

Power the fan from its own **12 V supply** with **common ground**. Pull tach
up to **3.3 V only** at the VIO1 input, **never to 12 V**. BP.5 is shared
with I2C1 SDA and connects to the on-board sensors through J18. A fitted
J18 shunt can load the tach line. LCD RES now uses BP.6 / GPIO11.
[Pin routing](spi-pinmux.md)

- `FAN <0..100>` sets the duty. `FAN STATUS` shows commanded duty, assumed
  timer rates, capture period, RPM, and observed timeout flags.
- `FAN STATS` reports the 10 Hz window. `FAN STATS RESET` and `SYS RESET`
  open a new window. A capture remains valid for up to 250 ms after it is
  observed. The timeout count records sampled sticky flags, which can coalesce.
- `FAN DIAG` shows pad transitions and GPT registers. `FAN PULLUP 0|1`
  toggles the internal pull-up for bring-up.
- `FAN CHECK [ms]` polls falling edges for 1,000 ms by default (100–5,000 ms).
  `ratio` is capture RPM divided by pad RPM. It should be near 1.0. A repeatable
  2.0 or 0.5 indicates a factor-of-two discrepancy. Check the GPT clock, edge
  counting, and the fan's actual pulses/rev. Both RPM calculations use the
  configured PPR, so an incorrect PPR alone scales both and cancels in the ratio.
  Zero pad edges give `ratio=na`. Take the reading with Wi-Fi idle and video off.
  Confirm the physical PWM frequency on GPIO18 at 50% duty. The printed
  `pwm_hz` comes from the assumed clock, and 100% produces a steady level.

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

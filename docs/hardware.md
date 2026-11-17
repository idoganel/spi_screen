# Board #2X and the 240x240 panel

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
| LCD RES | 18 | 3 | GPIO output |
| VCC / BLK | 3V3 | 1 | backlight always on |
| GND | GND | 20 | common ground |
| UART1 TX / RX | 5 / 6 | XDS110 | COM17, 115200, 8N1 |

GPIO33 belongs to the ET's 1.8 V VIO2 bank. Do not connect a panel output
or 3.3 V signal there. The SDK requires a MISO pin; moving it to GPIO33
frees GPIO15 for DC. Reset uses GPIO18 because GPIO4/BP.25 is behind the
LaunchPad ADC buffer. Set the UART jumpers toward XDS110. Keep the board's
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
| BTN-1 | 2 | 19 | Short release: +1; hold at least 600 ms: click |
| BTN-2 | 36 | 40 | Short release: -1; hold at least 600 ms: click |
| EC11 A / PHA | 10 | 5 | GPT1 channel 0; internal pull-up |
| EC11 B / PHB | 11 | 6 | GPT1 channel 1; internal pull-up |
| EC11 common | GND | 20 | Common for the two phase contacts |
| EC11 push | 17 | 4 | Switch between GPIO17 and GND; internal pull-up |

EC11 is **disabled by default** (`CC35_ENCODER=0`); GPIO10/11 are not remuxed
and GPT1 is not powered by the application. Enable only after removing the
**J15/J18 shunts** and wiring A/B/common. Follow the shunt-removal instructions
in [doom hardware-mods](../../../doom_cc35/docs/hardware-mods.md). GPT1 uses
IOSEL 9, not the contradictory summary-table value 10 (reference chip-limit #14).
GPIO17 is free in this project, which has no I2S or UART0 peripheral; this
assignment must not be copied into a reference DOOM image using I2S DIN there.
Leave GPIO0/BP.2 out of this wiring: it is not connected by default and shares
the slow-clock pad. The reference's newer push plan supersedes its older GPIO0
proposal. No resistor/buffer modification is needed for GPIO17/BP.4 here.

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
| RST | BP.3 | GPIO18 | |
| Lite | not connected | — | pulled high on the breakout: backlight on (H1: PWM later) |
| SO (MISO) | **not connected** | — | 3.3 V output; the firmware's POCI is GPIO33 on the 1.8 V VIO2 bank |
| CCS (SD CS), 3v3 (LDO out) | not connected | — | |

Panel settings confirmed with `LCD TEST` on board #2X: MADCTL `0x00`,
inversion ON, offsets 0/0, SPI mode 0 at 40 MHz (the firmware defaults).
Colour bars red/green/blue/white/black and border correct; fan UI upright.
Phone photos make the dark UI look washed out; the panel itself is fine.

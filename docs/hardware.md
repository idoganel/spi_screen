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

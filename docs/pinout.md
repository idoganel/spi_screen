# GPIO pinout (LP-EM-CC35X1ET, 16 MB product, 2026-11-29)

One page with every pin the product uses. Pin numbers and mux values come from the generated SysConfig of the
16 MB build (`build/mb16/0.3.0.0/syscfg/ti_drivers_config.{h,c}`, built from master `66bf57d`) and from
`platform/cc35xx/fan.c`. Wiring notes come from [hardware.md](hardware.md), the bring-up notes
there, and [spi-pinmux.md](spi-pinmux.md) (every SPI option, not repeated here).

**Not verified:** what is physically soldered on a given board. This page says what the firmware drives; check the
wires on the bench before powering.

## Power and levels

- **VIO1 = 3.3 V:** GPIO0-19 and GPIO36. Everything the LCD, fan, audio, buttons and console use is here.
- **VIO2 = 1.8 V (ET):** GPIO26-35. **Never connect a 3.3 V signal to these pins.** The X1 flash bus, the on-board LEDs and
  the LCD MISO placeholder are here.
- GPIO20-25 are the main flash pads (VDDSF). The application does not assign them in SysConfig; the SDK flash driver owns them.

## By BoosterPack header pin

| BP pin | GPIO | Bank | Signal | Mux (IOSEL) | Direction | Peripheral |
|---:|---:|---|---|---:|---|---|
| 1 | — | 3V3 | LCD VCC / BLK | — | power | panel supply, backlight always on |
| 3 | 18 | VIO1 | **Fan PWM** | 9 (`gpt0_2`) | out | GPT0 ch2, 25 kHz |
| 4 | 17 | VIO1 | **I2S DIN (SD1)** | 7 | out | audio DAC data |
| 5 | 10 | VIO1 | **Fan tach** | GPIO | in, falling-edge interrupt | stamped at 125 kHz, 2 pulses/rev |
| 6 | 11 | VIO1 | **LCD RES** | GPIO | out, idle high | |
| 7 | 27 | VIO2 | X1 flash SCLK | 4 | out | SPI0 (CONFIG_SPI_XFLASH), only if an X1 flash is fitted |
| 8 | 14 | VIO1 | **LCD SCLK** | 4 | out | SPI1, mode 0, 40 MHz |
| 9 | 33 | VIO2 | LCD POCI (MISO placeholder) | 4 | in | **leave unconnected**; the SDK requires a MISO pin |
| 11 | 15 | VIO1 | **LCD D/C** | GPIO | out | |
| 12 | 12 | VIO1 | **LCD CS** | 4 (`spi1_cs1`) | out, active low | hardware CS |
| 13 | 13 | VIO1 | **LCD MOSI** | 4 | out | SPI1 |
| 14 | 28 | VIO2 | X1 flash POCI / DO | 4 | in | SPI0 |
| 15 | 29 | VIO2 | X1 flash PICO / DI | 4 | out | SPI0 |
| 18 | 26 | VIO2 | X1 flash CS | GPIO | out, idle high | software chip select |
| 19 | 2 | VIO1 | **BTN-1 (NAV)** | GPIO | in, pull-down | pressed = high |
| 20 | — | GND | common ground (panel, fan, DAC) | — | | |
| 21 | — | 5 V | DAC module VIN | — | power | the PCM5100A module is noisy at 3.3 V |
| 22 | — | GND | DAC GND and MC | — | | |
| 37 | 16 | VIO1 | **I2S LRCK (WS)** | 7 | out | audio |
| 38 | 19 | VIO1 | **I2S BCK (SCK)** | 7 | out | audio, 64 BCK per frame |
| 40 | 36 | VIO1 | **BTN-2 (FUNC)** | GPIO | in, pull-down | pressed = high |

## By function

### LCD (Adafruit 1.54" 240x240 ST7789, product 3787)

| Panel pin | LaunchPad | GPIO | Notes |
|---|---|---:|---|
| Vin | BP.1 | — | 3V3 |
| Gnd | BP.20 | — | |
| SCK | BP.8 | 14 | |
| SI | BP.13 | 13 | |
| TCS | BP.12 | 12 | |
| D/C | BP.11 | 15 | |
| RST | BP.6 | 11 | moved from GPIO18 when the fan took GPT0 |
| Lite | not connected | — | pulled high on the breakout |
| SO | **not connected** | — | 3.3 V output; the firmware's POCI (GPIO33) is a 1.8 V pad |
| CCS, 3v3 | not connected | — | |

Host DMA: TX channel 0, RX channel 1.

### Fan (Delta EFC0812DB, 4-wire)

| Fan wire | LaunchPad | Notes |
|---|---|---|
| PWM | BP.3 (GPIO18) | |
| Tach | BP.5 (GPIO10) | pull up to **3.3 V only**, never 12 V. **Remove the J18 shunt**: BP.5 is also I2C1 SDA to the on-board sensors |
| GND | LaunchPad GND **and** the 12 V supply return | without a common ground the fan ignores PWM (measured 2026-11-27) |
| +12 V | separate supply | |

### Audio (WeAct PCM5100A module)

| Module | LaunchPad | GPIO |
|---|---|---:|
| BCK | BP.38 | 19 |
| LRCK | BP.37 | 16 |
| DIN | BP.4 | 17 |
| MCLK | GND | — |
| VIN | BP.21 (5 V) | — |
| GND | BP.22 | — |

Wire it unpowered. The speaker outputs are bridged, not ground. I2S uses a private pointer DMA, no host channel.

### Console and buttons

| Signal | GPIO | Header | Notes |
|---|---:|---|---|
| UART1 TX | 5 | XDS110 | mux 5, 4,000,000 baud on current images (115,200 fallback), UART DMA 2/3 |
| UART1 RX | 6 | XDS110 | |
| BTN-1 (NAV) | 2 | BP.19 | short release under 600 ms = SHORT, 600 ms hold = LONG |
| BTN-2 (FUNC) | 36 | BP.40 | same |
| LED red / green / blue | 34 / 30 / 35 | J19 | on-board, 1.8 V pads |

The jumpers for UART must point at the XDS110.

### Six WS2812B LEDs (SPI0, enabled in the 16 MB demo)

With `CC35_LED=1 CC35_XFLASH=0`, BP.15 (GPIO29, 1.8 V) feeds the
converter's low-side channel. BP.7 also carries SPI0 clock but stays
unconnected. The strip starts automatically at boot. Disconnect X1 and
use the [LED wiring and checks](led-poc.md) before powering up.

### X1 external flash (optional, SPI0 on VIO2)

Only for builds with `CC35_XFLASH=1` (the default 4 MB product). The 16 MB demo and the FE1c stress builds use
`CC35_XFLASH=0` and do not need these wires. The generated SysConfig for the 16 MB build still lists them.

| Flash signal | LaunchPad | GPIO |
|---|---|---:|
| CLK | BP.7 | 27 |
| DI / IO0 | BP.15 | 29 |
| DO / IO1 | BP.14 | 28 |
| /CS | BP.18 | 26 |
| /WP, /HOLD | 10 kOhm to 1.8 V | — |
| VCC | **1.8 V only**, metered rail near J11/J14 | — |

Details and the two supported package pinouts are in [hardware.md](hardware.md#external-flash-x1).

## Main flash (not a header pin)

The main flash is soldered on the LaunchPad, on the GPIO20-25 pads. Fitted on board `LS420DOM` (2026-11-29):
**Winbond W25Q12PW, 16 MB, 1.8 V**, 4 KiB sector erase, 3-byte addressing. The Toolbox names it `W25Q12PW`.
The old 4 MB part was IS25WJ032F. A 16 MB image will not boot on the 4 MB part and the reverse
([O1c-board-handoff.md](tasks/O1c-board-handoff.md#10-back-to-the-4-mb-board)).

## Pins that must stay free

| GPIO | BP | Why |
|---:|---:|---|
| 0 | 2 | not connected by default; shares the slow-clock pad |
| 3, 4 | 26, 25 | behind the ADC buffers, cannot drive outputs |
| 7, 8, 9 | — | SWDIO, SWCLK, logger |
| 10, 11 | 5, 6 | tach and LCD RES, but also I2C1 to the on-board sensors; J15 and J18 shunts off |
| 20-25 | — | main flash |
| 33 | 9 | VIO2: nothing but the unused LCD MISO placeholder |

## Differences from the older docs

- The encoder (EC11) rows in [hardware.md](hardware.md) are **historical**. GPIO10 is the fan tach and GPIO11 is LCD RES.
- LCD RES was on GPIO18 and GPIO4 before; it is now **GPIO11 / BP.6**.
- The panel's `Lite` and `SO` pins stay unconnected.
- The console runs at 4 Mbaud on current images, not 115,200. `tools/console.py` detects the rate.
- BTN-2 is **GPIO36 / BP.40**, a VIO1 pad outside the 0-19 range.

## Check on the bench before powering

1. J18 and J15 shunts removed when the fan and LCD RES are wired.
2. 12 V fan ground tied to the LaunchPad ground.
3. Nothing from a 3.3 V device on GPIO26-35.
4. DAC VIN on BP.21 (5 V), not 3.3 V.
5. UART jumpers toward the XDS110.

# CC3551E (CC35xx) SPI0 / SPI1 pin-mux options (LP-EM-CC35X1ET, board #2X)

Generated 2026-11-21, read-only research. All three register-level sources agree (see Uncertainties).

## 0. Ground facts

- Two SPI controllers, **SPI0** and **SPI1**. Each has CLK, PICO (SysConfig "MOSI"), POCI ("MISO") and **four** chip selects. The IOMUX/SysConfig names the selects **CS1..CS4**; SPI `CTL0.CSSEL` (TRM L59710-59716) calls them CS0..CS3. The SDK driver maps `SPIx_CSn` to `SPI_CSSEL_CS(n-1)` (SDK `ti/drivers/.meta/spi/SPIWFF3DMA.Board.c.xdt:87,112`). So IOMUX "spi1_cs1" = IP CS0 (what the LCD uses on GPIO12). There is no "CS0" name anywhere.
- **IOSEL value** = the `GPIOnPCFG.IOSEL` field value (5 bit). SysConfig "mode" = same number. Peripheral SPI mux values are only 4 (CLK/MOSI/MISO/CS1), 16 (CS2/3/4 and SPI1 CS2-4, SPI0 CS2-4), 17 (two odd duplicates) and 3 (two odd entries on GPIO32/GPIO35).
- Sources used:
  - **TRM** = `C:/Users/ido42/Documents/Repos/doom_cc35/build/trm.txt` (SWRU626 Dec 2025), per-pad tables `GPIOnPCFG` section 16.8.183-229, enumerated lines `Nh = name`. Cited as `TRM Lnnnn` (line of the `Nh = spiX_y` entry).
  - **SC** = SysConfig device data `C:/ti/sysconfig_1.28.0/dist/deviceData/CC3551E/CC3551E.json` (package `RSH` "56pin RSH", 35 GPIO pins; `muxes[]` x `peripheralPins[]` x `packages[].packagePin[].ball`). 48 SPI entries, all identical to TRM for GPIO2-37.
  - **HDR** = SDK `C:/ti/simplelink_wifi_sdk_10_20_00_39/source/ti/devices/cc35xx/inc/hw_iomux.h` (per-register `SEL_n: spiX_y` comments). 54 SPI entries, **identical to TRM** (including GPIO38-43).
  - **Guide** = LaunchPad guide SWRU629C (`doom_cc35/lp_trm.pdf`, text extract: Fig 2-17 header map, Table 2-5 ADC reroute, Table 2-8 VIO per header pin, 2.1.x jumpers).
  - **BoardJSON** = SDK `source/ti/boards/.meta/LP_EM_CC35X1ET.syscfg.json` (header pin <-> GPIO/ball map and resistor notes).
- Bank rule (matches your note, verified against Guide Table 2-8 for every header pin): **VIO1 (3.3 V) = GPIO0-19 and GPIO36; VIO2 = GPIO26-35 (must be 1.8 V on ET)**; GPIO20-25 are the xSPI flash pads (VDDSF, only `xspi_*`/wifi_gpio, **no SPI function**); GPIO7/8/9 are SWDIO/SWCLK/LOGGER pads (no SPI function); GPIO0 (SCLKI) and GPIO1 (LFXTALN) have no SPI function; GPIO36/37 have no SPI function.
- Signal assignment is per signal: each of CLK/PICO/POCI/CSn can go to any one of its listed pads independently, so buses can mix VIO1 and VIO2 pads (voltage then differs per line).
- Driver facts (SDK `ti/drivers/spi/SPIWFF3DMA.*`, `.meta/spi/SPIWFF3DMA.syscfg.js`): SysConfig requires CLK + POCI + PICO (the `duplex` option is hidden/read-only, so POCI is always required even for TX-only); CS is optional ("Three Pin" mode = no CS, then use any GPIO as CS yourself); the hardware CS pin is chosen from CS1..CS4 pads and `csnSel`/`csnPinMux` are fixed at build time; `SPIWFF3DMA_CMD_SET_CSN_PIN` re-muxes another pin but keeps the same `csnPinMux` and `csnSel` (code reading, not tested here), so it only fits pins that carry the same CSn at the same IOSEL.
- Any GPIO (not only the pads below) can be a plain GPIO chip select driven by software.

## 1. Main table (one row per peripheral, signal, GPIO)

BP pin: `BP.n*` = not connected by default (needs 0-ohm option). Use column = what spi_screen / the board does with that pad today.

| Peripheral | Signal | GPIO | IOSEL | Bank | BoosterPack pin | Board / spi_screen use | Sources |
|---|---|---|---|---|---|---|---|
| SPI0 | CLK | GPIO17 | 4 (0x4) | VIO1 3.3 V | BP.4 | I2S DIN | TRM L53154; HDR; SC |
| SPI0 | CLK | GPIO27 | 4 (0x4) | VIO2 1.8 V (ET) | BP.7 | free (xspi_data_5 unused) | TRM L53737; HDR; SC |
| SPI0 | PICO/MOSI | GPIO19 | 4 (0x4) | VIO1 3.3 V | BP.38 | I2S BCK | TRM L53277; HDR; SC |
| SPI0 | PICO/MOSI | GPIO29 | 4 (0x4) | VIO2 1.8 V (ET) | BP.15; BP.28* opt R20 | free (xspi_data_7 unused) | TRM L53861; HDR; SC |
| SPI0 | POCI/MISO | GPIO18 | 4 (0x4) | VIO1 3.3 V | BP.3 | LCD RES | TRM L53215; HDR; SC |
| SPI0 | POCI/MISO | GPIO28 | 4 (0x4) | VIO2 1.8 V (ET) | BP.14 | free (xspi_data_6 unused) | TRM L53799; HDR; SC |
| SPI0 | CS1 (IP CS0, CSSEL=0) | GPIO16 | 4 (0x4) | VIO1 3.3 V | BP.37 | I2S LRCK | TRM L53092; HDR; SC |
| SPI0 | CS1 (IP CS0, CSSEL=0) | GPIO26 | 4 (0x4) | VIO2 1.8 V (ET) | BP.18; BP.27* opt R17 | free (xspi_data_4 unused) | TRM L53676; HDR; SC |
| SPI0 | CS2 (IP CS1, CSSEL=1) | GPIO4 | 16 (0x10) | VIO1 3.3 V | BP.25 (via ADC4 buffer); BP.39* opt R6 | free, behind ADC buffer | TRM L52376; HDR; SC |
| SPI0 | CS2 (IP CS1, CSSEL=1) | GPIO11 | 16 (0x10) | VIO1 3.3 V | BP.6 | I2C1 SCL + on-board sensors (J15); EC11 B (off) | TRM L52797; HDR; SC |
| SPI0 | CS2 (IP CS1, CSSEL=1) | GPIO14 | 16 (0x10) | VIO1 3.3 V | BP.8 | LCD SCLK | TRM L52982; HDR; SC |
| SPI0 | CS2 (IP CS1, CSSEL=1) | GPIO30 | 16 (0x10) | VIO2 1.8 V (ET) | BP.17; BP.29* opt R23; BP.32* opt R24 | green LED (J19), DCAN TX | TRM L53937; HDR; SC |
| SPI0 | CS2 (IP CS1, CSSEL=1) | GPIO30 | 17 (0x11) | VIO2 1.8 V (ET) | BP.17; BP.29* opt R23; BP.32* opt R24 | green LED (J19), DCAN TX | TRM L53938; HDR; SC |
| SPI0 | CS2 (IP CS1, CSSEL=1) | GPIO34 | 16 (0x10) | VIO2 1.8 V (ET) | BP.31 | red LED (J19), DCAN RX | TRM L54182; HDR; SC |
| SPI0 | CS3 (IP CS2, CSSEL=2) | GPIO3 | 16 (0x10) | VIO1 3.3 V | BP.26 (via ADC5 buffer) | free, behind ADC buffer | TRM L52314; HDR; SC |
| SPI0 | CS3 (IP CS2, CSSEL=2) | GPIO10 | 16 (0x10) | VIO1 3.3 V | BP.5 | I2C1 SDA + on-board sensors (J18); EC11 A (off) | TRM L52735; HDR; SC |
| SPI0 | CS3 (IP CS2, CSSEL=2) | GPIO31 | 16 (0x10) | VIO2 1.8 V (ET) | BP.30* only (R26, NC by default) | free (no default header route) | TRM L53999; HDR; SC |
| SPI0 | CS3 (IP CS2, CSSEL=2) | GPIO32 | 16 (0x10) | VIO2 1.8 V (ET) | BP.10 | I2C0 SDA, on-board pull-up | TRM L54060; HDR; SC |
| SPI0 | CS3 (IP CS2, CSSEL=2) | GPIO35 | 17 (0x11) | VIO2 1.8 V (ET) | BP.33 (guide) / BP.36 (SDK json); BP.30* opt R26 | blue LED (J19), GPT0_1 | TRM L54248; HDR; SC |
| SPI0 | CS4 (IP CS3, CSSEL=3) | GPIO2 | 16 (0x10) | VIO1 3.3 V | BP.19 | BTN-1 (SW1, active high) | TRM L52250; HDR; SC |
| SPI0 | CS4 (IP CS3, CSSEL=3) | GPIO5 | 16 (0x10) | VIO1 3.3 V | BP.24 via ADC3 buffer/J6; BP.36* opt (guide) | UART1 TX console (XDS110) | TRM L52438; HDR; SC |
| SPI0 | CS4 (IP CS3, CSSEL=3) | GPIO6 | 16 (0x10) | VIO1 3.3 V | BP.23 via ADC2 buffer/J4; BP.35* opt (guide) | UART1 RX console (XDS110) | TRM L52502; HDR; SC |
| SPI0 | CS4 (IP CS3, CSSEL=3) | GPIO33 | 16 (0x10) | VIO2 1.8 V (ET) | BP.9 | SPI1 POCI placeholder, I2C0 SCL pull-up | TRM L54121; HDR; SC |
| SPI0 | CS4 (IP CS3, CSSEL=3) | GPIO35 | 16 (0x10) | VIO2 1.8 V (ET) | BP.33 (guide) / BP.36 (SDK json); BP.30* opt R26 | blue LED (J19), GPT0_1 | TRM L54247; HDR; SC |
| SPI1 | CLK | GPIO3 | 4 (0x4) | VIO1 3.3 V | BP.26 (via ADC5 buffer) | free, behind ADC buffer | TRM L52302; HDR; SC |
| SPI1 | CLK | GPIO10 | 4 (0x4) | VIO1 3.3 V | BP.5 | I2C1 SDA + on-board sensors (J18); EC11 A (off) | TRM L52723; HDR; SC |
| SPI1 | CLK | GPIO14 | 4 (0x4) | VIO1 3.3 V | BP.8 | LCD SCLK | TRM L52970; HDR; SC |
| SPI1 | CLK | GPIO32 | 4 (0x4) | VIO2 1.8 V (ET) | BP.10 | I2C0 SDA, on-board pull-up | TRM L54048; HDR; SC |
| SPI1 | CLK | GPIO35 | 3 (0x3) | VIO2 1.8 V (ET) | BP.33 (guide) / BP.36 (SDK json); BP.30* opt R26 | blue LED (J19), GPT0_1 | TRM L54234; HDR; SC |
| SPI1 | CLK | GPIO38 | 4 (0x4) | unknown (die pad, no ball) | not on RSH package | n/a | TRM L54415; HDR; not in SC |
| SPI1 | CLK | GPIO43 | 4 (0x4) | unknown (die pad, no ball) | not on RSH package | n/a | TRM L54716; HDR; not in SC |
| SPI1 | PICO/MOSI | GPIO6 | 4 (0x4) | VIO1 3.3 V | BP.23 via ADC2 buffer/J4; BP.35* opt (guide) | UART1 RX console (XDS110) | TRM L52490; HDR; SC |
| SPI1 | PICO/MOSI | GPIO13 | 4 (0x4) | VIO1 3.3 V | BP.13 | LCD MOSI | TRM L52908; HDR; SC |
| SPI1 | PICO/MOSI | GPIO34 | 4 (0x4) | VIO2 1.8 V (ET) | BP.31 | red LED (J19), DCAN RX | TRM L54170; HDR; SC |
| SPI1 | PICO/MOSI | GPIO40 | 4 (0x4) | unknown (die pad, no ball) | not on RSH package | n/a | TRM L54536; HDR; not in SC |
| SPI1 | PICO/MOSI | GPIO42 | 4 (0x4) | unknown (die pad, no ball) | not on RSH package | n/a | TRM L54657; HDR; not in SC |
| SPI1 | POCI/MISO | GPIO5 | 4 (0x4) | VIO1 3.3 V | BP.24 via ADC3 buffer/J6; BP.36* opt (guide) | UART1 TX console (XDS110) | TRM L52426; HDR; SC |
| SPI1 | POCI/MISO | GPIO15 | 4 (0x4) | VIO1 3.3 V | BP.11 | LCD DC (GPIO) | TRM L53031; HDR; SC |
| SPI1 | POCI/MISO | GPIO33 | 4 (0x4) | VIO2 1.8 V (ET) | BP.9 | SPI1 POCI placeholder, I2C0 SCL pull-up | TRM L54109; HDR; SC |
| SPI1 | POCI/MISO | GPIO39 | 4 (0x4) | unknown (die pad, no ball) | not on RSH package | n/a | TRM L54476; HDR; not in SC |
| SPI1 | POCI/MISO | GPIO41 | 4 (0x4) | unknown (die pad, no ball) | not on RSH package | n/a | TRM L54596; HDR; not in SC |
| SPI1 | CS1 (IP CS0, CSSEL=0) | GPIO4 | 4 (0x4) | VIO1 3.3 V | BP.25 (via ADC4 buffer); BP.39* opt R6 | free, behind ADC buffer | TRM L52364; HDR; SC |
| SPI1 | CS1 (IP CS0, CSSEL=0) | GPIO11 | 4 (0x4) | VIO1 3.3 V | BP.6 | I2C1 SCL + on-board sensors (J15); EC11 B (off) | TRM L52785; HDR; SC |
| SPI1 | CS1 (IP CS0, CSSEL=0) | GPIO12 | 4 (0x4) | VIO1 3.3 V | BP.12 | LCD CS (spi1_cs1) | TRM L52847; HDR; SC |
| SPI1 | CS1 (IP CS0, CSSEL=0) | GPIO31 | 4 (0x4) | VIO2 1.8 V (ET) | BP.30* only (R26, NC by default) | free (no default header route) | TRM L53987; HDR; SC |
| SPI1 | CS1 (IP CS0, CSSEL=0) | GPIO32 | 3 (0x3) | VIO2 1.8 V (ET) | BP.10 | I2C0 SDA, on-board pull-up | TRM L54047; HDR; SC |
| SPI1 | CS2 (IP CS1, CSSEL=1) | GPIO15 | 16 (0x10) | VIO1 3.3 V | BP.11 | LCD DC (GPIO) | TRM L53043; HDR; SC |
| SPI1 | CS2 (IP CS1, CSSEL=1) | GPIO16 | 16 (0x10) | VIO1 3.3 V | BP.37 | I2S LRCK | TRM L53104; HDR; SC |
| SPI1 | CS2 (IP CS1, CSSEL=1) | GPIO26 | 16 (0x10) | VIO2 1.8 V (ET) | BP.18; BP.27* opt R17 | free (xspi_data_4 unused) | TRM L53688; HDR; SC |
| SPI1 | CS3 (IP CS2, CSSEL=2) | GPIO17 | 16 (0x10) | VIO1 3.3 V | BP.4 | I2S DIN | TRM L53166; HDR; SC |
| SPI1 | CS3 (IP CS2, CSSEL=2) | GPIO27 | 16 (0x10) | VIO2 1.8 V (ET) | BP.7 | free (xspi_data_5 unused) | TRM L53749; HDR; SC |
| SPI1 | CS4 (IP CS3, CSSEL=3) | GPIO18 | 16 (0x10) | VIO1 3.3 V | BP.3 | LCD RES | TRM L53227; HDR; SC |
| SPI1 | CS4 (IP CS3, CSSEL=3) | GPIO28 | 16 (0x10) | VIO2 1.8 V (ET) | BP.14 | free (xspi_data_6 unused) | TRM L53811; HDR; SC |
| SPI1 | CS4 (IP CS3, CSSEL=3) | GPIO29 | 16 (0x10) | VIO2 1.8 V (ET) | BP.15; BP.28* opt R20 | free (xspi_data_7 unused) | TRM L53873; HDR; SC |

## 2. Per-GPIO view (every GPIO that appears above, all its SPI functions)

Single-function pads: GPIO2, 12, 13, 19 (plus GPIO15 = SPI1 only, GPIO30 = SPI0 only, both with two entries). Pads that carry both an SPI0 and an SPI1 function (one pad can serve only one at a time): GPIO3, 4, 5, 6, 10, 11, 14, 16, 17, 18, 26, 27, 28, 29, 31, 32, 33, 34, 35.

| GPIO | Ball (RSH 56-pin) | Bank | BoosterPack | Use today | All SPI functions (IOSEL) |
|---|---|---|---|---|---|
| GPIO2 | 46 | VIO1 3.3 V | BP.19 | BTN-1 (SW1, active high) | SPI0 CS4 (16) |
| GPIO3 | 44 | VIO1 3.3 V | BP.26 (via ADC5 buffer) | free, behind ADC buffer | SPI0 CS3 (16); SPI1 CLK (4) |
| GPIO4 | 43 | VIO1 3.3 V | BP.25 (via ADC4 buffer); BP.39* opt R6 | free, behind ADC buffer | SPI0 CS2 (16); SPI1 CS1 (4) |
| GPIO5 | 42 | VIO1 3.3 V | BP.24 via ADC3 buffer/J6; BP.36* opt (guide) | UART1 TX console (XDS110) | SPI0 CS4 (16); SPI1 POCI/MISO (4) |
| GPIO6 | 41 | VIO1 3.3 V | BP.23 via ADC2 buffer/J4; BP.35* opt (guide) | UART1 RX console (XDS110) | SPI0 CS4 (16); SPI1 PICO/MOSI (4) |
| GPIO10 | 36 | VIO1 3.3 V | BP.5 | I2C1 SDA + on-board sensors (J18); EC11 A (off) | SPI0 CS3 (16); SPI1 CLK (4) |
| GPIO11 | 35 | VIO1 3.3 V | BP.6 | I2C1 SCL + on-board sensors (J15); EC11 B (off) | SPI0 CS2 (16); SPI1 CS1 (4) |
| GPIO12 | 34 | VIO1 3.3 V | BP.12 | LCD CS (spi1_cs1) | SPI1 CS1 (4) |
| GPIO13 | 33 | VIO1 3.3 V | BP.13 | LCD MOSI | SPI1 PICO/MOSI (4) |
| GPIO14 | 32 | VIO1 3.3 V | BP.8 | LCD SCLK | SPI0 CS2 (16); SPI1 CLK (4) |
| GPIO15 | 31 | VIO1 3.3 V | BP.11 | LCD DC (GPIO) | SPI1 POCI/MISO (4); SPI1 CS2 (16) |
| GPIO16 | 30 | VIO1 3.3 V | BP.37 | I2S LRCK | SPI0 CS1 (4); SPI1 CS2 (16) |
| GPIO17 | 29 | VIO1 3.3 V | BP.4 | I2S DIN | SPI0 CLK (4); SPI1 CS3 (16) |
| GPIO18 | 28 | VIO1 3.3 V | BP.3 | LCD RES | SPI0 POCI/MISO (4); SPI1 CS4 (16) |
| GPIO19 | 27 | VIO1 3.3 V | BP.38 | I2S BCK | SPI0 PICO/MOSI (4) |
| GPIO26 | 19 | VIO2 1.8 V (ET) | BP.18; BP.27* opt R17 | free (xspi_data_4 unused) | SPI0 CS1 (4); SPI1 CS2 (16) |
| GPIO27 | 18 | VIO2 1.8 V (ET) | BP.7 | free (xspi_data_5 unused) | SPI0 CLK (4); SPI1 CS3 (16) |
| GPIO28 | 17 | VIO2 1.8 V (ET) | BP.14 | free (xspi_data_6 unused) | SPI0 POCI/MISO (4); SPI1 CS4 (16) |
| GPIO29 | 16 | VIO2 1.8 V (ET) | BP.15; BP.28* opt R20 | free (xspi_data_7 unused) | SPI0 PICO/MOSI (4); SPI1 CS4 (16) |
| GPIO30 | 14 | VIO2 1.8 V (ET) | BP.17; BP.29* opt R23; BP.32* opt R24 | green LED (J19), DCAN TX | SPI0 CS2 (16); SPI0 CS2 (17) |
| GPIO31 | 13 | VIO2 1.8 V (ET) | BP.30* only (R26, NC by default) | free (no default header route) | SPI0 CS3 (16); SPI1 CS1 (4) |
| GPIO32 | 12 | VIO2 1.8 V (ET) | BP.10 | I2C0 SDA, on-board pull-up | SPI0 CS3 (16); SPI1 CLK (4); SPI1 CS1 (3) |
| GPIO33 | 11 | VIO2 1.8 V (ET) | BP.9 | SPI1 POCI placeholder, I2C0 SCL pull-up | SPI0 CS4 (16); SPI1 POCI/MISO (4) |
| GPIO34 | 9 | VIO2 1.8 V (ET) | BP.31 | red LED (J19), DCAN RX | SPI0 CS2 (16); SPI1 PICO/MOSI (4) |
| GPIO35 | 8 | VIO2 1.8 V (ET) | BP.33 (guide) / BP.36 (SDK json); BP.30* opt R26 | blue LED (J19), GPT0_1 | SPI0 CS3 (17); SPI0 CS4 (16); SPI1 CLK (3) |
| GPIO38 | - | unknown (die pad, no ball) | not on RSH package | n/a | SPI1 CLK (4) |
| GPIO39 | - | unknown (die pad, no ball) | not on RSH package | n/a | SPI1 POCI/MISO (4) |
| GPIO40 | - | unknown (die pad, no ball) | not on RSH package | n/a | SPI1 PICO/MOSI (4) |
| GPIO41 | - | unknown (die pad, no ball) | not on RSH package | n/a | SPI1 POCI/MISO (4) |
| GPIO42 | - | unknown (die pad, no ball) | not on RSH package | n/a | SPI1 PICO/MOSI (4) |
| GPIO43 | - | unknown (die pad, no ball) | not on RSH package | n/a | SPI1 CLK (4) |

Pads with no SPI function at all (so never an SPI option): GPIO0, GPIO1, GPIO7-9, GPIO20-25 (xSPI flash, VDDSF), GPIO36, GPIO37, GPIO44-48 (TRM L54749-54970: xspi_clk_input / xspi_data_n_ram only).

## 3. Candidate configurations (facts and conflicts only)

Notation: pad (BP.n, bank). "Displaces" = current spi_screen/board function on that pad.

### (a) SPI0 as a separate 3.3 V bus (all VIO1)
The only 3.3 V SPI0 triple is fixed by the mux: CLK only on GPIO17|GPIO27, PICO only on GPIO19|GPIO29, POCI only on GPIO18|GPIO28, so a 3.3 V bus must use **GPIO17 / GPIO19 / GPIO18**.

| Set | CLK | PICO | POCI | CS | Displaces |
|---|---|---|---|---|---|
| a1 | GPIO17 (BP.4) | GPIO19 (BP.38) | GPIO18 (BP.3) | spi0_cs1 on GPIO16 (BP.37, IOSEL 4) | I2S DIN, I2S BCK, LCD RES, I2S LRCK (all four) |
| a2 | same | same | same | spi0_cs2 on GPIO4 (BP.25, behind ADC4 buffer unless R41/R50 removed + R70 fitted), or GPIO11 (BP.6, I2C1 SCL / EC11 B / sensors via J15), or GPIO14 (BP.8, LCD SCLK) | I2S DIN, BCK, LCD RES + the CS pad's function |
| a3 | same | same | same | spi0_cs3 on GPIO3 (BP.26, ADC5 buffer), or GPIO10 (BP.5, I2C1 SDA / EC11 A / sensors via J18) | I2S DIN, BCK, LCD RES + CS pad's function |
| a4 | same | same | same | spi0_cs4 on GPIO2 (BP.19, BTN-1), GPIO5 (UART1 TX console), GPIO6 (UART1 RX console) | I2S DIN, BCK, LCD RES + that CS pad's function |
| a5 | same | same | same | software GPIO CS on any free VIO1 pad (GPIO0 BP.2 is NC / slow-clock pad; GPIO3 and GPIO4 are free but buffered) and driver "Three Pin" mode | I2S DIN, BCK, LCD RES |

I2S DIN/BCK/LRCK and LCD RES would then need new pads (not analysed here). All SPI0 pins are untested in this project; only SPI1 on GPIO12/13/14 (+GPIO33 MISO) has run on the board.

### (b) SPI0 as a separate 1.8 V bus (VIO2 default LaunchPad SPI0 pins)
| Set | CLK | PICO | POCI | CS | Displaces |
|---|---|---|---|---|---|
| b1 (SDK `LP_SPI0` default) | GPIO27 (BP.7) | GPIO29 (BP.15) | GPIO28 (BP.14) | spi0_cs1 on GPIO26 (BP.18, IOSEL 4) | **Nothing in current use.** GPIO26-29 are `xspi_data_4..7` (octal flash only; unused, board has quad flash). Optional header routes BP.27*/28* (I2S WCLK/MCLK) and R17/R20 are NC. |
| b2 | same | same | same | spi0_cs2 on GPIO30 (BP.17, IOSEL 16 or 17; green LED via J19; DCAN TX) or GPIO34 (BP.31, red LED, DCAN RX) | LED (J19) |
| b3 | same | same | same | spi0_cs3 on GPIO31 (no default header pin; BP.30* via R26), GPIO32 (BP.10, I2C0 SDA), GPIO35 (IOSEL 17; blue LED; BP.33 or BP.36) | I2C0 SDA / blue LED / none for GPIO31 |
| b4 | same | same | same | spi0_cs4 on GPIO33 (BP.9, SPI1 POCI placeholder + I2C0 SCL pull-up) or GPIO35 (IOSEL 16) | SPI1 POCI placeholder / blue LED |
| b5 | same | same | same | CS on a VIO1 pad (3.3 V level) e.g. spi0_cs1 GPIO16 | I2S LRCK (and the CS line is 3.3 V while the rest is 1.8 V) |

A 1.8 V flash (e.g. Winbond 1.8 V part) connects directly to b1; a 3.3 V flash (IS25LP032) needs level shifting on all four lines. Mixed-bank buses are possible per signal (e.g. CLK GPIO17 3.3 V with PICO GPIO29 1.8 V) but give mixed levels.

### (c) SPI1 shared with the LCD, 3.3 V MISO
Common to all: CLK GPIO14 (BP.8), PICO GPIO13 (BP.13), LCD CS = spi1_cs1 GPIO12 (BP.12) unchanged. Only three POCI pads exist for SPI1 on this package: **GPIO5, GPIO15, GPIO33** (GPIO39/41 are die-only).

| Set | POCI | Flash CS | Displaces |
|---|---|---|---|
| c1 | GPIO15 (BP.11, VIO1 3.3 V, IOSEL 4) | software GPIO, or hardware spi1_cs1 on GPIO4 / GPIO11 / (GPIO31, GPIO32 are 1.8 V), spi1_cs2 on GPIO16 (IOSEL 16), spi1_cs3 on GPIO17, spi1_cs4 on GPIO18 | **LCD DC must leave GPIO15** (new pad needed). Flash CS on GPIO16/17/18 would also take I2S LRCK / DIN / LCD RES; GPIO11 takes I2C1 SCL/EC11 B; GPIO4 is ADC4-buffered |
| c2 | GPIO5 (VIO1 3.3 V, IOSEL 4) | as c1 (but GPIO15 stays DC, so spi1_cs2 on GPIO15 is not usable) | UART1 TX console to XDS110 (GPIO5 is wired to the XDS110 via J6/J7; BP.24 only through ADC3 buffer) |
| c3 | GPIO33 (VIO2 1.8 V, current placeholder) with a **unidirectional 3.3 V -> 1.8 V level shifter on the flash SO line only** (flash MISO output must not reach a 1.8 V pad directly) | software GPIO or spi1_cs1 pads as above | Nothing displaced. BP.9/GPIO33 also has the I2C0 SCL on-board pull-up (value/rail not found) which loads the net. |
| c4 | GPIO33 directly, **1.8 V flash** (Winbond 1.8 V variant) | any pad | CLK/PICO/CS from VIO1 are 3.3 V and would overdrive the 1.8 V flash; level shifters on CLK, PICO and CS (3.3 -> 1.8 V), MISO direct |

Limits of sharing (code reading, SDK driver): one `SPI_Handle` per peripheral with a fixed `csnSel` + `csnPinMux`; adding a second hardware CS pad via `SPIWFF3DMA_CMD_SET_CSN_PIN` only works for pads that carry the same CSn at the same IOSEL (spi1_cs1: GPIO4, 11, 12, 31; GPIO32 uses IOSEL 3). Otherwise use a software GPIO CS.

### (d) Other
- **d1. Fan-out of one SPI1 signal to two pads (inferred, untested):** the IOMUX is per pad, so nothing in the TRM forbids selecting `spi1_clk` on GPIO14 (3.3 V) and again on GPIO32 or GPIO35 (1.8 V), `spi1_mosi` on GPIO13 and GPIO34, with POCI on GPIO33. A 1.8 V device could then share SPI1 without shifters on CLK/MOSI; its CS must be a software GPIO (a duplicated spi1_cs1 on GPIO31 would assert with the LCD CS). Displaces I2C0 SDA (GPIO32) or blue LED (GPIO35), red LED (GPIO34), and the 3.3 V MISO problem of (c) remains.
- **d2. Whole SPI1 on VIO2 (SDK header example, `SPIWFF3DMA.h:412-415`):** CLK GPIO32 (BP.10), PICO GPIO34 (BP.31), POCI GPIO33 (BP.9), CS1 GPIO31 (no default header pin). 1.8 V bus; the LCD (3.3 V, SPI1 today) could then not stay on SPI1 on VIO1. Only usable if the LCD moves to SPI0 (which forces GPIO17/GPIO19 + a POCI pad, see (a)).
- **d3. SPI1 on UART1 pads:** GPIO5 (POCI), GPIO6 (PICO) exist as SPI1 pads, GPIO3 (CLK) and GPIO4 (CS1) too: an SPI1 set CLK GPIO3, PICO GPIO6, POCI GPIO5, CS1 GPIO4 is all VIO1 but takes both console UART pads and two ADC-buffered pads. Listed only for completeness.
- **d4. SPI1 on GPIO10/11/3/4/5/6 cluster:** CLK GPIO10 (BP.5, IOSEL 4), CS1 GPIO11 (BP.6) (these two are the I2C1/sensor/encoder pads, J15/J18 matter) + PICO GPIO6, POCI GPIO5 / or GPIO15 (conflicts DC).
- **d5. SPI0 CS pads as extra chip selects while SPI0 itself is unused:** spi0_cs2..cs4 pads are only selectable as SPI0 outputs, so a SPI0 CS is useless without SPI0 clocking; use plain GPIO instead.

## 4. Uncertainties and source disagreements

1. **TRM vs SysConfig vs hw_iomux.h:** for GPIO2-37 all 48 SPI entries are identical in all three. TRM and hw_iomux.h (54 entries, mutually identical) additionally list SPI1 on GPIO38 (CLK), GPIO39 (POCI), GPIO40 (PICO), GPIO41 (POCI), GPIO42 (PICO), GPIO43 (CLK), all IOSEL 4, which SysConfig does not list because the RSH 56-pin package has no ball for them (SysConfig lists only GPIO0-6, 10-37). Those pads carry `xspi_cs_ram`/`xspi_reset_ram`/`xspi_dqs` and look like stacked-PSRAM/die-only pads (inferred); their bank is unknown. TRM L43737 says "GPIO0 to GPIO44" while PCFG tables go to GPIO48.
2. **Odd mux entries, identical in all sources but unproven:** GPIO30 `spi0_cs2` at both IOSEL 16 and 17 (TRM L53937-53938), GPIO35 `spi0_cs3` at 17 and `spi0_cs4` at 16 (L54247-54248), GPIO32 `spi1_cs1` at IOSEL 3 and `spi1_clk` at 4 (L54047-54048), GPIO35 `spi1_clk` at IOSEL 3 (L54234). The reference repo already found one TRM pinmux contradiction elsewhere (GPT1, chip-limit #14), so these deserve a board test. Only IOSEL 4 for GPIO12/13/14 (SPI1) and GPIO33 (POCI) has run on this project.
3. **Wrong device file risk:** `sysconfig/dist/deviceData/CC3500/CC3500.json` (different part, other ball numbers) lists CS2-CS4 at IOSEL 22/23 instead of 16/17. It is not the CC3551E; ignore it for the ET board.
4. **Header numbering for GPIO35 and GPIO5/6:** Guide Fig 2-17/Table 2-8 put GPIO35 (GPT0_1 / blue LED) on **BP.33**, Logger BP.34, UART1 RX GPIO6 BP.35*, UART1 TX GPIO5 BP.36*. SDK BoardJSON puts GPIO35 on **BP.36**, UART1 RX/TX on NC BP.33/34, Logger BP.35. SysConfig `boosterpack.N` names follow BoardJSON. doom_cc35 hardware-mods already follows the Guide ("BP.36 is not GPIO35's header pin"). Also BoardJSON lists BP.30 (GPIO31) and BP.32 (GPIO30) without a not-connected mark, but its own comments say R26=NC / R24=NC by default and the Guide marks BP.27*-30* and BP.32* as not connected. I used the Guide.
5. **Bank per pad:** verified for every header pad via Guide Table 2-8 (raw text order recovered from `pdftotext`); GPIO31 and GPIO35 appear only on the BP.30 row ("GPIO31, GPIO35", VIO2). Pad voltage tolerance of VIO2 pins to 3.3 V is not stated beyond "VIO2 must be 1.8 V on ET to prevent damage" (Guide p.17); treated as not 3.3 V tolerant (inferred). No datasheet was available locally, so GPIO38-43 banks are unknown.
6. **Stacked PSRAM pads on ET:** TRM Figure 8-2 / table (L29436, L29483) says "PSRAM CS on VIO2", with DQS and reset also needed. The IOMUX pads that offer `xspi_cs_ram` / `xspi_dqs` / `xspi_reset_ram` are among GPIO30, 31, 32, 34, 35, 36, 37 (TRM). Which one(s) the ET die uses was not found in any local source. Board #2X works with GPIO33, GPIO36 and the LEDs in use, but GPIO30/31/32/34/35 use for SPI should be confirmed against the ET schematic / datasheet (unconfirmed).
7. **On-board loads not quantified (no full schematic):** I2C0 (GPIO32/33) and I2C1 (GPIO10/11) both have on-board pull-ups (Guide 2.1.2; resistor value and rail not stated); sensors BMA/TMP on I2C1 behind J15/J18; LEDs GPIO30/34/35 behind J19 (LED EN); BTN-1/BTN-2 pull to 3.3 V when pressed; ADC buffers U7/U10 on GPIO3/4/5/6 (Guide Table 2-5; bypass R41/R50->R70 for GPIO4, R72/R74->R78 for GPIO3, R44/R52->R71 for GPIO6, R73/R75->R79 for GPIO5); R29-R33/R67 left pads route GPIO10-15 to the header (default), right pads to the unpopulated SD slot J3.
8. **CS naming:** IOMUX `spiN_csM` = IP CS(M-1) is inferred from the SDK Board.c template (`csnSel = digit - 1`) and the TRM CSSEL field; the TRM never states the mapping.
9. **Two pads carrying one SPI signal at once (d1)** is not documented either way (inferred from per-pad IOMUX structure).
10. **Driver constraints** quoted above come from reading `SPIWFF3DMA.c/.h` and its SysConfig template; not exercised in this task.

## 5. Reviewer note (2026-11-21)

The ET board's own SDK file (`source/ti/boards/.meta/LP_EM_CC35X1ET.syscfg.json:433-452`) defines
`LP_SPI0` as SCLK=GPIO27 (BP.7), PICO=GPIO29 (BP.15), POCI=GPIO28 (BP.14), with GPIO26 (BP.18) marked
as `SPI_CSN`. TI therefore treats GPIO26-29 as the standard BoosterPack SPI bus on the ET LaunchPad,
even with stacked PSRAM. This supports configuration b1. The SPI0 pads on board #2X are still untested.

## 6. Shortlist (2026-11-21, owner moving the EC11/QDEC to VIO2)

1. **VIO2 available:** SPI0 b1 (GPIO27/29/28 + CS GPIO26). A 3.3 V flash needs a 4-line level shifter.
2. **VIO1 only, separate bus (owner requirement: the flash must not share the LCD bus, so the next
   animation can load during full-speed playback).** SPI0 is forced onto CLK GPIO17 (BP.4), POCI GPIO18 (BP.3)
   and PICO GPIO19 (BP.38), which displaces I2S DIN, LCD RES and I2S BCK. I2S on VIO1 (TRM PCFG, IOSEL):
   bclk = GPIO13 (LCD MOSI), 19, 4 (IOSEL 6), 6 (0x11, console RX); wclk = GPIO12 (LCD CS), 16, 6;
   data0 = GPIO11, 18, 3; data1 = GPIO10, 17, 4. Resulting set (LCD on SPI1 unchanged):

   | Function | GPIO | BP | Note |
   |---|---|---|---|
   | flash CLK (spi0_clk, 4) | 17 | BP.4 | was I2S DIN |
   | flash SO (spi0_poci, 4) | 18 | BP.3 | was LCD RES |
   | flash SI (spi0_pico, 4) | 19 | BP.38 | was I2S BCK |
   | flash CS (spi0_cs2, 16) | 11 | BP.6 | J15 removed; was EC11 B |
   | I2S DIN (i2s_data1, 7) | 10 | BP.5 | J18 removed; was EC11 A; still SD1 |
   | I2S BCK (i2s_bclk, **6**) | 4 | BP.25 | needs ADC4 bypass (R41/R50 out, R70 0 ohm); IOSEL 6 entry unproven |
   | I2S LRCK (i2s_wclk, 7) | 16 | BP.37 | unchanged |
   | LCD RES | none, or GPIO3 | BP.26 | tie panel RST high and use ST7789 SWRESET; or GPIO3 after ADC5 bypass (R72/R74 out, R78 0 ohm) |

   Rejected: sharing SPI1 with the LCD (MISO GPIO15). It halves the bus time the video needs.
   Swapping (LCD to SPI0, flash to SPI1) moves the proven LCD and still needs I2S BCK on GPIO4.
3. QDEC on VIO2 (TRM PCFG tables, IOSEL 9 = gpt1_n): GPT1 ch0 = GPIO31 (BP.30 only with R26 fitted),
   ch1 = GPIO32 (BP.10, I2C0 pull-up on board) or GPIO30 (BP.17, green LED, remove J19).
   It does not collide with SPI0 b1. GPT0 ch0/ch1 = GPIO26 and GPIO27/35 would collide with b1.

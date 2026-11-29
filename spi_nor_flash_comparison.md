# SPI NOR flash — erase and program performance comparison

Five devices, with emphasis on 4 KiB sector erase latency. Compiled from the preceding conversation; datasheet values and links have not been independently reverified for this export. W25Q12PW is retained as supplied; confirm the full ordering code before selecting a device.

## Erase and program timing

All timing cells show **typical / maximum**. Erase times are in milliseconds except chip erase, which is in seconds. Page program times are in microseconds.

| Parameter | PY25Q256LC | W25Q12PW | IS25WJ128F | PY25Q128LA | MX25U12843G |
|---|---:|---:|---:|---:|---:|
| Manufacturer | Puya | Winbond | ISSI | Puya | Macronix |
| Capacity | 256 Mbit | 128 Mbit | 128 Mbit | 128 Mbit | 128 Mbit |
| Capacity (MiB) | 32 | 16 | 16 | 16 | 16 |
| Sector size | 4 KiB | 4 KiB | 4 KiB | 4 KiB | 4 KiB |
| Sector erase (ms) | 20 / 240 | 30 / 400 | 90 / 300 | 50 / 240 | 35 / 400 |
| 32 KiB block erase (ms) | 100 / 800 | 90 / 800 | 150 / 800 | 160 / 800 | 170 / 1000 |
| 64 KiB block erase (ms) | 150 / 1200 | 120 / 1000 | 200 / 1200 | 200 / 1200 | 300 / 2000 |
| Page program (µs) | 250 / 2400 | 120 / 1500 | 400 / 2400 | 500 / 2400 | 360 / 3000 |
| Chip erase (s) | 64 / 160 | 10 / 100 | 32 / 80 | 50 / 120 | 55 / 150 |
| Supply voltage (V) | — | — | — | 1.65–2.0 | 1.65–2.0 |
| Maximum clock (MHz) | — | — | — | 133 | 133 |
| Erase suspend latency max. (µs) | — | — | — | 30 | 25 |
| Endurance (P/E cycles) | — | — | — | 100,000 | 100,000 |

— = not established in the preceding comparison, not necessarily unsupported.

## Macronix factory mode

Previously reported factory-mode timings (typical):

| Operation | Normal mode | Factory mode |
|---|---:|---:|
| Sector erase | 35 ms | 20 ms |
| 32 KiB erase | 170 ms | 100 ms |
| 64 KiB erase | 300 ms | 200 ms |
| Page program | 360 µs | 300 µs |

Reported restrictions: maximum 50 factory-mode P/E cycles, 20–45 °C, 1.8–2.0 V, no suspend commands. Intended for manufacturing rather than normal runtime use. Verify against the applicable datasheet revision.

## Datasheet references from the preceding comparison

- [Puya PY25Q256LC V1.5](https://www.puyasemi.com/download_path/%E6%95%B0%E6%8D%AE%E6%89%8B%E5%86%8C/Flash%20%E8%8A%AF%E7%89%87/PY25Q256LC_Datasheet_V1.5.pdf)
- [Winbond W25Q12PW](https://datasheet.ersaelectronics.com/static/datasheets/winbond-electronics-corporation/winbond-electronics-corporation-w25q12pwxgiq-tr.pdf)
- [ISSI IS25WJ128F](https://www.issi.com/WW/pdf/25WJ128F.pdf)
- [Puya PY25Q128LA V1.5](https://www.puyasemi.com/download_path/Flash/PY25Q128LA_Datasheet_V1.5.pdf)
- [Macronix MX25U12843G V1.6](https://www.macronix.com/Lists/Datasheet/Attachments/9220/MX25U12843G%2C%201.8V%2C%20128Mb%2C%20v1.6.pdf)

These links and numerical specifications are carried forward from the conversation, not newly validated. Consult the original AC characteristics tables before relying on them for engineering limits.

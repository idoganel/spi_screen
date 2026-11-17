# What we can reuse from doom_cc35

Survey of `C:\Users\ido42\Documents\Repos\doom_cc35` (same chip and board), done
2026-11-17 so we don't build the same thing twice. Paths below are relative to
that repo unless they start with `spi_screen`. Its `secrets/` folder was not
part of the survey.

## Already in spi_screen

| doom_cc35 source | spi_screen | Notes |
|---|---|---|
| `platform/cc35xx/st7789.*` | `platform/cc35xx/st7789.*` | F1, with the DTCM 8-bit DMA path added |
| `scripts/build-fw.ps1`, `flash.ps1`, `check.ps1`, `firmware/cc35xx/*` | same names | F1 |
| `prof.*`, `bringup.*`, `stdio_cc35.c` | `platform/cc35xx/` | F1 |
| `encoder.*` | `platform/cc35xx/encoder.*`, `input*` | F3 |
| UART loader design (`wadwire`, `wadrx`, `tools/wadload.py`) | `tools/packload.py` | A2 |
| `tools/memmap.py` | `tools/memmap.py`, `scripts/memmap.ps1`, `docs/memory-map.md` | Classifier adapted (LVGL/UI/assets/display/wifi) |
| `tools/ccs_probe.py`, `firmware/cc35xx/ccs/cc35x1e_xds110.ccxml` | `tools/ccs_probe.py`, `firmware/cc35xx/ccs/` | Ported 2026-11-17; see "Debugging without the console" |
| `wifi*`, `web.c`, `setup_net.c`, `web_protocol.*`, `wifi_setup.*` HTTP parser + tests, `tools/wifi.py` | A3 (in progress) | Includes the FakePort no-credential-leak tests |

## Worth reusing later

| Path | What it does | When | Effort | Doom coupling to remove |
|---|---|---|---|---|
| `platform/common/boot_settings.{c,h}` + `platform/cc35xx/standalone.c` (`standalone_read/erase/write`, `standalone_store`, `standalone_can_write`, NOINIT `boot_pending`) | Two-slot (A/B) 4 KiB flash records with CRC, survive a power cut; a NOINIT record carries data across a soft reset and is committed early in boot; erase → program → read-back verify → header last | Flash persistence of packs/settings | Small (A/B core is storage-callback based, host-testable); significant for the XMEM flash glue | Wi-Fi network list, autostart, WAD offsets and header |
| PSRAM survives a soft reset at `0x60001000` (doom `docs/chip-limits.md` #13) | Boot chain rewrites only the first 4 KiB of PSRAM; doom kept its decoded WAD there across soft resets (0.46 s vs 13 s) | A3 follow-up: an uploaded pack survives `RESET` | Small (A2's PSRAM region already starts at `0x60001000`; needs a validity header + CRC check at boot) | — |
| `tools/baudtest.py` + `platform/common/telem.{c,h}` + `tools/telemetry.py` | UART speed sweep (doom: 4 Mbaud board→PC error-free); framed binary telemetry (A5 5A, type, len, payload, CRC32) | Faster `packload.py`; per-frame stats without printf | Small (decoder), significant (firmware side) | HELLO/BENCH/WAD frame types |
| `tools/udpecho.py` | Sequence-numbered UDP echo: loss, RTT min/avg/p99 | Wi-Fi latency/throughput tests (A3/A4) | Small | UDP-only |
| `tools/standalone_audit.py`, `setup_audit.py`, `wifi_cost.py`, `memory_plan.py` | Map-based audits: flash layout, NOINIT size/placement, DRAM-free floor, Wi-Fi vs no-Wi-Fi cost | Extend `tools/fw_audit.py` once Wi-Fi/flash land | Small | Hard-coded addresses, `doom*` patterns |
| `firmware/cc35xx/configure-memory.ps1` | Templated SysConfig edits (PSRAM, flash part, Wi-Fi heap) and the TI POSIX realloc/calloc adapter patch | A3 Wi-Fi build variant | Small | Doom syscfg name, audio pin |
| `tests/*_stubs/` pattern | Stub SDK headers so firmware modules run in host tests | New Wi-Fi/XMEM/display stubs for `check.ps1` | Small | — |
| `tools/lcdsniff/` (Pico 2 PIO sniffer, `PROTOCOL.md`, tests) | Passively rebuilds the panel image from the SPI bus | Verify all transport modes without a camera | Drop-in, but the Pico 2 must be built; wiring uses the old pin map | — |
| `platform/common/lcd_qr.*` + `third_party/qrcodegen` | QR code into a pixel buffer | Not needed: LVGL has `lv_qrcode` (show the board's URL after DHCP) | — | — |

## Looked at, not useful

- DOOM input/UDP controller tools (`doomkeys.py`, `doomrun.py`, `doomudp.py`, `inputproto.py`).
- Audio (`tools/sfxwav/`, audio/mixer/sfx code and tests).
- Multiplayer networking (`net_udp_*`, `net_lobby`, solo/3-player test scripts).
- LCD transport benches (`video_pipe`, `lcd_udma*`, `lcd_pipe`, `vpipe_bench`, `bench.c`, `spi_diag.c`): covered by `prof.c`, `lcd_buffers`, `lvport`; `docs/udma.md` is reference only.
- DOOM timedemo regression (`tests/golden`, `frame_crc.*`), `bootflow.*`.
- doom's `knob.*`/`encoder.*` (we have F3's), DOOM benchmarks, logic-analyser captures, M-task planning docs.

## Notes

- **No firmware OTA exists in doom.** Only flash-layout constants in `tools/standalone_audit.py` (`bl2_*`, `wifi_connectivity_*`, `vendor_specific_*`), useful orientation if we add firmware OTA.
- Toolbox commands: `programming`, `programming_and_debug`, `debug`, `full_flash_erase` are allowed; `activation`, `enter_rma`, `factory_programming` are forbidden (doom `docs/hardware.md` §2).
- `firmware/cc35xx/ccs/` in doom holds TI's CCS Clang code-coverage skill (under `.claude/skills` and `.codex/skills`); only useful if we adopt CCS projects for on-target coverage.
- Claude can read doom_cc35 and the TI SDK/tool folders without prompts via spi_screen's local `.claude/settings.local.json` (not committed).

## Debugging without the console (ported)

If the board hangs or faults (e.g. during Wi-Fi bring-up):

```powershell
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -Debug
C:\ti\ccs2100\ccs\scripting\python\run.bat tools\ccs_probe.py `
  C:\Users\ido42\Documents\Repos\spi_screen\firmware\cc35xx\ccs\cc35x1e_xds110.ccxml `
  C:\Users\ido42\Documents\Repos\spi_screen\build\fw\spi_screen.out `
  main,cc35_app,lvport_task,input_task
```

It walks the listed breakpoints and prints PC, SP and the call stack at each;
if the core doesn't reach the next one it halts and prints CFSR/HFSR (fault
status). Once the core has run freely and idled, halting can fail with -2062:
use breakpoints, or run `flash.ps1 -Debug` again.

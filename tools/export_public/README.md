# CC35xx fan display

This proof of concept runs an LVGL 9.6 fan controller on a TI CC35xx and a
240×240 ST7789 display. The Windows simulator uses the same UI. The board
streams LZ4-compressed video with I2S audio, accepts asset packs over Wi-Fi
or UART, and supports AES-SIV firmware updates on selected flash layouts.
An optional SPI0 driver controls six WS2812B LEDs.

## Start on Windows

Use Windows 11, Visual Studio 2026 C++ Build Tools (MSVC 19.51, x86 tools),
a Windows SDK, CMake 4.2+, Git, Python 3.14 and ffmpeg on PATH. Install
`pyserial`, `PySide6`, `XlsxWriter` and `cryptography` in the Python
environment used for the tests and panel. LVGL is included.

Run these commands in PowerShell at the repository root.

```powershell
powershell -ExecutionPolicy Bypass -File scripts/check.ps1
.\build\host\Debug\spi_sim.exe
```

The check configures CMake with `-A Win32` for 32-bit pointers, builds
the simulator and pack encoder, and runs CTest and the firmware host tests.
In the simulator press **P** for performance statistics or **B** for colour
bars. For a headless run, try the following commands.

```powershell
.\build\host\Debug\spi_sim.exe --dump 1234 build\fan.bmp --scene fan --format rgb565
.\build\host\Debug\spi_sim.exe --bench 30 --scene full --format rgb565s --band-rows 34
python -B tools/demo_clips.py
```

The last command makes synthetic test clips under `build/demo/`. Bring your
own video for custom packs. See [assets](docs/assets.md) and
[audio](docs/audio.md) for the formats and [alternative Windows build](docs/build-here.md)
for LLVM-MinGW.

## Hardware and firmware

The default target is the LP-EM-CC35X1ET with 8 MiB stacked PSRAM and
4 MiB IS25WJ032F flash. Wire an ST7789 module with chip select to SPI1.
Check the [pinout](docs/pinout.md) and [hardware notes](docs/hardware.md)
for voltage domains, fan PWM and tach, buttons, and the optional PCM5100A.
The [LED bench](docs/led-poc.md) uses SPI0 instead of the external NOR.

Install TI SimpleLink Wi-Fi SDK 10.20.00.39, TI Arm Clang 4.0.4 LTS,
SysConfig 1.28, CCS 21 (GNU Make) and Wi-Fi Toolbox 4.3.23 separately.
Check [tool paths](firmware/cc35xx/paths.mk). After the host build, run

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -Unsigned
```

The wrapper runs `tools/assetpack.py testpack` with `--short` and the host
encoder to create the default `ASSET_PACK` at `build/assets-short.bin`
when absent. The unsigned build links and audits memory placement. For a
signed image run the same command without `-Unsigned` with a configured
Toolbox installation. The repository supplies no signing keys. Verify the
board's flash layout and key configuration before programming. Specify your
XDS110 serial with `-Serial` and replace `COMx` with your application UART
in the [firmware guide](docs/firmware.md).

## Demo panel

Try the PC panel without a board first.

```powershell
python -B tools/demo_gui.py --replay tests/fixtures/demo_gui/showcase.log
```

For live playback, create the default RAM pack with a synthetic five-second
clip or substitute your own input with audio for `build/sample.mkv`.

```powershell
ffmpeg -f lavfi -i testsrc2=size=240x240:rate=30 -f lavfi -i sine=frequency=440 -t 5 -c:v ffv1 -c:a pcm_s16le build/sample.mkv
python -B tools/assetpack.py build build/demo-av.bin --video v_real build/sample.mkv --seconds 5 --audio-codec adpcm
```

Create `build/wifi.json` locally using this format and keep it out of source
control.

```json
{"ssid":"YOUR_NETWORK","security":"WPA2","password":"YOUR_PASSWORD"}
```

Run `python -B tools/demo_gui.py` and select the actual serial port in
**Settings** before connecting. The panel saves `build/demo_gui.json`.
Use the RAM source for the pack above. For optional flash playback and
install tests on the **16 MiB W25Q12PW** layout only, build both demo
versions with a `v_new` clip.

```powershell
python -B tools/assetpack.py build build/flash-av.bin --video v_new build/sample.mkv --seconds 4 --audio-codec adpcm
powershell -ExecutionPolicy Bypass -File scripts/build-16mb-demo.ps1 -AssetPack build/flash-av.bin
```

This produces the panel's `build/mb16/update-0.4.0.0.siv` and
`build/mb16/update-0.4.0.0-tampered.siv` for testing from version 0.3.
Use these public demo keys and the HTTP upload service only in an isolated
test environment. Read the [update protocol](docs/siv-ota.md) and
[panel guide](docs/demo-gui.md) before installing an image.

## Licences

Project code is under the [MIT licence](LICENSE). LVGL has its own
[MIT licence](third_party/lvgl/LICENCE.txt). Retain the notices and
licences of bundled components and adapted sources. The build patches
selected TI SDK files from your local installation in the build directory.
Those files remain subject to TI's licence. The SDK, private signing keys
and project video media are excluded.

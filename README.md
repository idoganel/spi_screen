# SPI dryer-fan display proof of concept

Shared LVGL 9.6 UI for a 240x240 ST7789 on TI CC35xx, with a 32-bit Windows
simulator. F2 builds signed firmware with runtime DTCM/DMEM transports and
LVGL stats; board validation is pending. See [firmware.md](docs/firmware.md).

## Build and check

Windows 11, CMake 4.2+, Visual Studio 2026 C++ Build Tools (MSVC 19.51, x86
tools), and a Windows 10/11 SDK are required. LVGL is vendored; no downloads are
needed. Run from the repository root in PowerShell:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/check.ps1 -Clean
powershell -ExecutionPolicy Bypass -File scripts/check.ps1 -Config Release
```

The script configures with `-A Win32`, builds, and runs CTest. Logs, test BMPs,
MSVC maps and temporary files stay under `build/`. Our C code uses C11 and
`/W4 /WX`; LVGL is a separate library with `/W0`. SDK and toolset paths are
explicit, and MSVC file tracking is disabled to keep scratch files in the repo.
`-Clean` deletes only `build/host`, so omit it when preserving the other build
configuration. The Debug executable remains at `build/host/Debug/spi_sim.exe`.

## Run

```powershell
.\build\host\Debug\spi_sim.exe
```

A 240x240 dark fan screen appears at 2x zoom (also subject to Windows DPI
scaling). It sweeps from 0 to 100% and back in eight seconds, changing the
temperature, heat segments, mode, and fan rotation. `P` toggles the FPS/CPU
overlay; `B` switches between the fan and full-screen moving colour bars.
Mouse input uses the Windows pointer driver. Arrows and Enter are mapped by
the Windows keypad driver into the default LVGL group; the screen currently
has no editable controls. Close the window to exit.

```powershell
.\build\host\Debug\spi_sim.exe --dump 1234 build\fan.bmp --scene fan --format rgb565
.\build\host\Debug\spi_sim.exe --dump 1234 build\fan-swapped.bmp --scene fan --format rgb565s
.\build\host\Debug\spi_sim.exe --bench 30 --scene full --format rgb565s --band-rows 34
.\build\host\Debug\spi_sim.exe --bench 30 --scene fan --format rgb565
```

Dump directories must already exist. Dumps are deterministic 24-bit 240x240
BMPs with performance overlay hidden and paused. RGB565 and swapped RGB565
must produce identical BMPs. Invalid arguments and write failures return a
nonzero exit status. Dump times are limited to 600000 ms; bench counts are
1..1000000; band heights are 1..240.

## Rendering and measurement

`ui/` uses only LVGL and standard C; all scene updates take an explicit time.
Headless mode replaces the tick callback, starts at zero, advances in 16 ms
steps and renders the final remainder. The demo's rotation is the analytical
integral of its speed triangle, so calls at a given time always agree. The
three rounded fan blades draw directly into a 40x40 object; only that rectangle
is invalidated by rotation. Changed speed, temperature, heat and mode update
only their affected widgets.

The memory display uses partial rendering and two `240 * band_rows * 2` byte
buffers (default 16,320 bytes each, 34 rows, matching firmware). LVGL packs partial dirty rectangles with a
stride based on their width; full-width bands have 480-byte stride. Its synchronous flush
copies each rectangle into a persistent host frame, accounting for stride and
normalizing byte order only in the capture. The renderer itself draws the
selected pixel format. Band counts are flush calls, and bytes count actual
rectangle pixel payload, excluding row padding. For full-screen redraw at 34
rows this is exactly 8 bands and 115200 bytes per frame. Fan rectangles vary.
The headless capture frame and buffers are host-only, outside LVGL's 64 KiB pool.

Bench excludes the initial warm-up frame, then advances by 16 ms per measured
frame. QueryPerformanceCounter brackets the timer handler plus any remaining
refresh, excluding scene updates and including the synchronous capture copy.
Numbers are relative host render/capture time, with no simulated SPI latency,
DMA overlap, or wire bandwidth. Smaller dirty areas can fit fewer bytes than
their buffer stride. Host and target use matching packed rectangle stride.
Default 34-row bands fit the SDK's 16383-byte DMA limit; user-selected
full-width bands above 34 rows do not fit one DMA job.

## LVGL choices and F2 follow-up

`config/lv_conf.h` derives its choices from the v9.6 template: RGB565 and swapped
RGB565 software drawing only, 64 KiB built-in heap, 16 ms refresh, Montserrat
14/20/48, complex arcs/lines, sysmon and its observer dependency. Themes, image
formats, filesystems, demos, examples, other renderers and display drivers are
disabled. CC35 uses `SPI_TARGET_CC35`; host uses `SPI_TARGET_HOST`.

**S1 spec deviation required by vendored LVGL:** the native Windows driver
has a compile-time error unless `LV_USE_OS == LV_OS_WINDOWS`, so the host uses
that OS backend for the driver's window thread and LVGL mutex. CC35 retains
`LV_OS_NONE`. The Windows IME handler also unconditionally references keyboard
and textarea classes, so keyboard, textarea and buttonmatrix are host-only
dependencies. They are not instantiated. Vendored files are unchanged.

With OS support enabled, LVGL also runs its single SW draw unit on a worker
thread. Global `lv_deinit()` intermittently hung after a completed capture;
its Windows draw teardown uses `TerminateThread`. The one-shot simulator
deletes its display and frees capture buffers, then leaves global renderer
cleanup to process exit. This avoids the observed hang without changing LVGL.
Target builds with `LV_OS_NONE` do not use that worker path.

F2 places the 64 KiB pool and static LVGL task stack in DMEM, shares F1's draw
buffers, installs the RTOS tick callback and async flush/wait port, and audits
the signed image/map. Runtime pool/stack headroom and transport performance
still require board measurements; see the F2 procedure in `docs/firmware.md`.

The board console defaults to 4 Mbaud (8N1). To connect at 115200 or build a
legacy-rate image, see [Console baud](docs/firmware.md#console-baud).

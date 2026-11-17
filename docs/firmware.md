# F1 firmware: offline built, board test pending

This application contains a UART line console, ST7789 driver and transport
benchmark. It uses no LVGL yet. No game, application Wi-Fi/network, audio,
WAD, standalone state, raw/tune diagnostic or memory-controller uDMA path is
linked. The proven TI boot packaging still includes TI's separate WSOC image;
that is distinct from linking a Wi-Fi driver into the application map.

## Build, sign and inspect

From this worktree's root in Windows PowerShell:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -Clean
powershell -ExecutionPolicy Bypass -File scripts/test-fw-host.ps1
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -DryRun
```

The fixed configuration is board #2X, PSRAM=1, IS25WJ032F, OTA disabled,
115200 baud. Tool locations are in `firmware/cc35xx/paths.mk`; environment
variables or `-MakeVariables NAME=value` override tool paths. The board
configuration is intentionally not selectable in F1. There is no need for
the reference `configure-memory.ps1`: SysConfig already contains the one
fixed proven configuration.

The build wrapper validates that `build/` and `build/fw/` are regular directories
inside this worktree before cleaning, and confines TEMP/TMP to `build/fw/temp`.
`stage-toolbox.ps1` copies Toolbox into `build/fw/toolbox-runtime` so its
installation-relative logs/cache stay here. SDK and reference trees are read-only.
The copied TI makefile's explicit `tool_settings.json` target avoids device
auto-detection. Signing follows the reference exactly: `sdk_example_key`,
`classic_rot`, and the staged Toolbox
`flash-images-builder/signing_module/sign.py`. No private key is copied into
source. Fuse updates, factory reset and protected-storage programming are off.

The wrapper fails on project compiler warnings, missing artifacts or a failed
`tools/fw_audit.py`. It leaves:

| Path under `build/fw/` | Purpose |
|---|---|
| `spi_screen.out` | Target ELF with debug symbols |
| `spi_screen.map` | Region and input-section placement |
| `memory.json` | Size/configuration/placement audit evidence |
| `build.log` | Compiler/linker/signing output |
| `syscfg/` | Generated pin, DMA, RTOS and boot settings |
| `toolbox/primary_vendor_image.sign.bin` | Signed application image |
| `toolbox/tool_settings.json` | Programmer manifest with absolute artifact paths |

Rebuild after moving the worktree. This task's spec exempts F1 from the
S1-owned `scripts/check.ps1`; the standalone host test script is the merge hook.
It uses Win32 MSVC `/W4 /WX`, explicit installed Windows SDK/toolset discovery
and the reference's disabled tracker settings for restricted sessions.

F2 hooks: `EXTRA_SOURCE_DIRS` lists additional directories containing C files;
`EXTRA_INCLUDE_PATHS` lists includes (use absolute forward-slash paths when
invoking make directly). Both are empty in F1. All target files receive
`SPI_TARGET_CC35=1` and `LV_CONF_PATH` pointing to this repository's
`config/lv_conf.h`; that S1-owned file is not needed or created by F1.

## Transport contract

`st7789_write_async(px, n, order)` takes a **pixel count**, with exactly one
outstanding write. Keep the source unchanged until `st7789_wait()` returns.
Set a window first; writes cannot exceed its remaining pixels. Commands and
chunk advancement run in the owning task; the completion callback posts a
static semaphore with the same ISR-yield handling as the reference.

| Source | `ST7789_ORDER_NATIVE` (CPU RGB565) | `ST7789_ORDER_WIRE` (high byte first) |
|---|---|---|
| Aligned DMEM | Direct 16-bit SPI DMA | Direct 8-bit SPI DMA |
| Aligned DTCM | CPU swap/stage into DMEM, then 8-bit DMA | **Direct 8-bit SPI DMA** |
| Flash / PSRAM / unaligned | CPU swap/stage into DMEM, then 8-bit DMA | CPU stage into DMEM, then 8-bit DMA |

No path ever requests 16-bit DMA from DTCM. The maximum pixel chunk is
8,191 pixels / 16,382 bytes, below the SDK's 16,383-byte job limit and preserving
whole pixels. TX staging and explicit RX storage remain in DMEM.

Address classification uses **linker-exported half-open bounds**:
DTCM `[0x20000000, 0x2000ffff)`, DMEM `[0x28000db0, 0x28080000)`.
The ET configuration generates memory mode 0, DTCM=64 KiB, ITCM=32 KiB;
the linker retains the reference/SDK's conservative final DTCM byte exclusion.
The low DMEM boot/connectivity prefix is excluded. Range checks avoid pointer
addition overflow and require halfword alignment. The audit verifies the
generated memory mode, DTCM size, DMA channels and all `.internalRAM` inputs.

The DTCM and DMEM ping-pong pairs each occupy **32,640 bytes**. Each band is
**34 rows / 16,320 bytes**, giving seven full bands plus a final two-row band.
Fill/render the next buffer while the previous DMA runs, wait, then submit.
Both pairs and driver staging have dedicated audited input sections.

`st7789_swap_inplace()` handles leading halfwords, word pairs and odd tails.
The target pair loop uses CMSIS `__REV16` and alias-safe 32-bit loads/stores;
it runs from CRAM through `.TI.ramfunc` / startup BINIT copying. The host
reference checks the same pair operation and tail/alignment cases.
`st7789_switch_us()` measures cumulative 8/16-bit close/reopen cost since the
last window setup. A full-frame window avoids paying it at every band.

## Console

Commands are case-insensitive. Lines are bounded to 127 characters; overlong
lines are rejected through the next newline. Backspace and CR/LF are supported.

| Command | Result |
|---|---|
| `HELP` | List commands |
| `MEM` | Static DTCM/DMEM used/free; FreeRTOS heap current/minimum free |
| `LCD INIT` | Reset panel and restore defaults: 240x240, MADCTL=00, inversion=1, offsets=0/0, 40 MHz |
| `LCD TEST` | Five bars, one-pixel border, red/green/blue/white corner markers, using dmem16 |
| `LCD FILL <hex>` | Solid native RGB565 color |
| `LCD SRC dmem16` | Same test picture via native DMEM + 16-bit DMA |
| `LCD SRC dtcm8` | Same picture rendered directly in wire order in DTCM + 8-bit DMA |
| `LCD SRC dtcm8c` | Same picture rendered native in DTCM, REV16 swapped, then 8-bit DMA |
| `LCD BENCH [frames]` | Default 30, range 1..1000; all three paths with the same gradient |
| `LCD MADCTL <hex>` | Reinitialize with chosen orientation/RGB-BGR bits |
| `LCD INVERT 0\|1` | Reinitialize inversion setting |
| `LCD OFFSET <x> <y>` | Reinitialize RAM offset, rejecting out-of-RAM windows |
| `LCD SPEED <hz>` | Request 100 kHz..40 MHz; report actual divider-derived clock |

Each successful LCD command prints `LCD OK`, configuration, actual clock and
switch time. At boot expect build ID/date/time, board/flash/PSRAM configuration,
`TIMEBASE`, `LCD INIT OK`, memory summary, help and prompt. The build ID is
HEAD's short SHA; it does not imply the worktree has been committed.

`BENCH` prints `frame_us`, decimal effective `MB/s`, `render_us`, `swap_us`,
`switch_us`, `band_rows=34` and `actual_hz`. Time covers window setup,
rendering, optional swap, DMA submission/wait and frame switches; render/swap
are cycle-counter intervals around CPU work (interrupt costs can be included).
No console output occurs inside the frame loop. Totals are 64-bit and sampled
per frame to avoid the 32-bit cycle counter's 26.84 s wrap at 160 MHz. Power
policy is disabled/restored around the benchmark to preserve the reference's
SysTick/DWT timing across DMA waits. Swap time should be zero for dmem16/dtcm8
and positive for dtcm8c. These are synthetic rendering costs, not LVGL results.

Wire-only theory at 40 MHz: **5.000 MB/s**, **23,040 us/frame**, **43.40 FPS**.
A full 34-row band takes 3,264 us; the final two rows take 192 us. Real frame
time should be greater because of commands, driver gaps and CPU work. The
relative mode ranking and actual swap/render times require the board.

## Board test procedure for Claude (not executed by F1)

1. Connect the 240x240 CS-equipped panel using [hardware.md](hardware.md).
   Close every COM17 consumer before programming; leave the debugger detached.
   Review `build/fw/memory.json` and the signed artifacts, then run:

   ```powershell
   powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -Serial LS4205DO
   ```

   Expect the programmer command to target LS4205DO and finish successfully.
   This is the minimal application's layout, not the reference stored-data
   layout; preserve any desired old data separately before replacing it.

2. Open **COM17, 115200 baud, 8N1, no flow control**, then reset physically.
   Expect the F1 build/configuration banner, `TIMEBASE` near 160,000,000 Hz,
   `LCD INIT OK`, positive memory/heap free counts, help and `> `. The panel is
   initialized; its initial pixel contents are unspecified until a draw command.

3. Send, in order:

   ```text
   HELP
   MEM
   LCD INIT
   LCD TEST
   LCD FILL F800
   LCD FILL 07E0
   LCD FILL 001F
   LCD SRC dmem16
   LCD SRC dtcm8
   LCD SRC dtcm8c
   LCD BENCH 30
   MEM
   ```

   HELP lists the commands and MEM prints static used/free plus heap current/
   minimum. INIT reports `actual_hz=40000000`. TEST shows red, green, blue,
   white, black vertical bars, a 1-pixel white border outside the corner
   markers, and 12x12 corner markers: red TL, green TR, blue BL, white BR.
   FILL commands give solid red, green and blue. All three SRC images must be
   visually identical, complete, and stable, each returning `LCD OK`.
   **Failed dtcm8** can show alternate dark-pixel vertical stripes, garbled
   bytes, missing bands or wrong colors; a hang/no completion is also a failure.
   Do not accept `LCD OK` alone as proof of correct DMA.

   BENCH displays a full gradient and emits one line per path with 34-row bands,
   positive frame/render times, 8/16-bit switch costs, and swap time only for
   dtcm8c. Compare throughput against the wire bound above. Record every line,
   heap minimum and visual result for F2; MEM's static counts should not change.

4. Exercise runtime controls, drawing TEST after every adjustment:

   ```text
   LCD MADCTL 08
   LCD TEST
   LCD MADCTL 00
   LCD INVERT 0
   LCD TEST
   LCD INVERT 1
   LCD MADCTL 80
   LCD OFFSET 0 80
   LCD TEST
   LCD INIT
   LCD SPEED 20000000
   LCD BENCH 5
   LCD SPEED 40000000
   LCD TEST
   ```

   MADCTL 08 swaps red/blue relative to 00. Inversion changes color response;
   restore the setting with correct colors. MY=80 plus Y=80 should give a
   complete vertically reversed image without clipping; INIT restores defaults.
   SPEED reports 20 MHz then 40 MHz; the 20 MHz wire floor is 46,080 us/frame.
   A 40 MHz result much faster than 23,040 us indicates a timing/transfer bug.
   Also try lowercase `lcd test`, invalid `LCD FILL 10000`, `LCD BENCH 0` and
   `LCD OFFSET 0 81`: valid lowercase works, invalid inputs print ERROR and
   preserve a usable console (the offset must be tested with default MADCTL).

## Evidence and limitations

Final clean-build snapshot (2026-11-17):

| Item | Used | Free / capacity |
|---|---:|---:|
| Signed application | 41,776 B | 3,117,056 B payload limit |
| ELF including debug | 497,748 B | -- |
| DTCM | 52,772 B | 12,763 B free |
| DMEM | 72,976 B | 447,808 B free |
| CRAM | 2,208 B | 30,560 B free |
| PSRAM | 0 B | 8,388,608 B free |
| FreeRTOS heap (included above) | 16,384 B reserved | Runtime free/minimum requires `MEM` |

Region counts above are from the linker map. Runtime MEM reports the contiguous
tail after the allocated linker group: DMEM used=72,992/free=447,792, because it
also accounts for the 16-byte alignment gap before that group. DTCM counts agree.
Compiler warnings: project **0**, generated/SDK **0**. Win32 tests **2/2** pass.

Host tests cover chunk limits, band size, overflow-safe/injectable address
classification, all memory/order DMA policies, swap alignment/tails, the full
test picture's wire order and actual console dispatch/validation with mocks.
Only a target build verifies TI headers/ABI, linker fit, CRAM execution
placement, SysConfig pins/channels, signing and exclusion of unwanted objects.
Only hardware can verify secure boot, physical wiring/offset/color settings,
the SDK's actual 8-bit DMA reads from DTCM, ISR scheduling, stack headroom and
the measured performance ranking. No hardware, network or secret-file access
was performed during implementation.

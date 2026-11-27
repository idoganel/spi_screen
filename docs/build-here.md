# Building and testing on a PC without Visual Studio

The official host check stays `scripts/check.ps1` (MSVC Win32, `/W4 /WX`). This page covers the
LLVM-MinGW alternative (task T0). MSVC remains the reviewer's reference.

## Host build and tests (LLVM-MinGW i686 + Ninja)

```
powershell -ExecutionPolicy Bypass -File scripts/check-mingw.ps1 [-Clean] [-Config Debug|Release] [-Profile]
```

Prints `CHECK PASS (mingw, ...)`. Build dir `build/host-mingw`, logs `check-<Config>-*.log` there. Tool
directories are found under `%LOCALAPPDATA%\Microsoft\WinGet\Packages`; override with parameters
(`-LlvmMingwBin -CMakeBin -NinjaDir -PythonDir -FfmpegBin`) or env vars (`SPI_LLVM_MINGW_BIN`,
`SPI_CMAKE_BIN`, `SPI_NINJA_DIR`, `SPI_PYTHON_DIR`, `SPI_FFMPEG_BIN`, `SPI_WINGET_PACKAGES`). PATH is changed
for the script process only (python3 before Python 2.7, ffmpeg added).

Manual equivalent: `cmake -S . -B build/host-mingw -G Ninja -DSPI_TOOLCHAIN=mingw -DCMAKE_BUILD_TYPE=Debug
-DCMAKE_C_COMPILER=<i686-w64-mingw32-clang> -DCMAKE_CXX_COMPILER=<i686-w64-mingw32-clang++>`.

Verified here (Debug and Release): all 31 CTest tests pass: unit tests, `assetpack`, simulator
`--dump`/`--bench`, input sim, ffmpeg tests. Not run by `check-mingw.ps1`: `scripts/test-fw-host.ps1`
(firmware host helpers; it still needs vswhere/MSVC).

## Differences from MSVC

- Warnings: `-Wall -Wextra -Werror` instead of `/W4 /WX`; different diagnostics, so code clean in one may
  warn in the other. Both are enforced only in our sources; LVGL is `-w` (MinGW) / `/W0` (MSVC).
- LVGL's Windows driver needs `-Wno-incompatible-pointer-types` under clang (`size_t*` vs `SIZE_T*`).
- `test_asset_xstore` / `test_asset_stream` get `-Wno-unused-function -Wno-unused-but-set-global`
  (shared fixture header, unused helpers).
- C11 atomics: MSVC needs `/experimental:c11atomics` (`spi_atomics()`); clang has them natively.
- No `/MAP` file for `spi_sim`; no `/MP4`; `_CRT_SECURE_NO_WARNINGS` and `WIN32_LEAN_AND_MEAN`/`NOMINMAX` stay set on both (harmless on MinGW).
- Timeouts for `dumps_fan`, `bench_and_arguments`, `asset_ffmpeg` are 90 s on MinGW (15 s on MSVC): each `spi_sim`
  start costs about 0.8 s on this PC.
- Floating point and struct layout are the same i686 ABI width as MSVC Win32 (4-byte pointers), but
  bit-exact output differences between the two compilers are not ruled out (the dump tests only compare
  formats within one build).

## Firmware build (TI Clang from `C:/ti/ti-cgt-armllvm_release`)

```
scripts/build-fw.ps1 [-AssetPack build/host-mingw/assetpack.exe] -MakeVariables "TICLANG_ARMCOMPILER=C:/ti/ti-cgt-armllvm_release GMAKE=C:/ti/ccs2110/ccs/utils/bin/gmake.exe"
```

`tiarmclang --version` reports `TI Arm Clang Compiler 4.0.4.LTS` (same as the repo expects; only the folder name differs).
`-AssetPack` selects the host encoder, `build/host-mingw/assetpack.exe` is also found automatically, and a
`GMAKE=` make variable now also selects the make executable.

For a checkout under a path with spaces such as `...\OneDrive - TEXAS INSTRUMENTS\...`,
`build-fw.ps1` runs make from the repo root and uses repo-relative worktree paths.
Compiler and linker dependencies outside the worktree use the installed tool paths.
`TEMP` and `TMP` are absolute for Toolbox.

Working command (python3 and ffmpeg must be reachable, `python` on PATH is 2.7, so put `C:\python3` first):

```
$env:PATH = 'C:\python3;C:\dev	oolsfmpegfmpeg-9.1-essentials_buildin;' + $env:PATH
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables "TICLANG_ARMCOMPILER=C:/ti/ti-cgt-armllvm_release GMAKE=C:/ti/ccs2110/ccs/utils/bin/gmake.exe"
```

### Incremental firmware builds

Run `scripts/build-fw.ps1` again to reuse firmware objects in the selected build
directory. Product variants share `build/fw`. OTA lite keeps its existing
`build/ota-lite/<version>/<variant>` directories.

- TI Clang lists each C file's headers in a `.obj.d` file. A config touch
  rebuilds the LVGL objects and any firmware objects that include it.
- Each object has a stamp of its compiler command, including per-file flags and
  the source path. A global flag change rebuilds the C objects that receive
  it. `CC35_HSM_BLOCKING` applies to `main_app.c` and `siv_hsm.c`. Only the
  startup banner sources receive the commit ID. The product banner uses the
  commit time in UTC, or `SOURCE_DATE_EPOCH` if set.
- SysConfig, the SDK prepare scripts and LVGL manifest generation preserve
  unchanged inputs. The embedded asset object tracks the pack contents and
  selected path. The ELF and map relink when their object list, flags, inputs
  or libraries change. Toolbox re-signs the vendor image when the ELF changes.
- Compilation defaults to the logical CPU count. Pass `-Jobs N` or set
  `MAKE_JOBS=N` to override it. Configuration and Toolbox signing run in
  sequence. The warning count reads the diagnostics for every object in the
  current link, including reused objects.

Use `-Clean` for a cold build, to check reproducibility, or after replacing
tools or headers in place while preserving their timestamps. Routine source,
header and flag changes need no clean.

### Benchmark timeline

`CC35_BENCH_TRACE` takes `0` or `1` and defaults to `CC35_SIV_OTA`.
Enable the timeline on the default product with `-MakeVariables CC35_BENCH_TRACE=1`.
Disable it on the SIV product with `-MakeVariables "CC35_SIV_OTA=1 CC35_BENCH_TRACE=0"`.
Product `BENCH INFO` reports the resulting capability. Per-play gap statistics
are available either way. Lite omits the product timeline. Use `-Unsigned`
for an offline link and PSRAM placement audit.

### BLD1 measurements

Measured on the Core i7-14700K review PC with 28 logical CPUs, CCS GNU Make
4.4.1 and TI Arm Clang 4.0.4.LTS. The serial FORCE and parallel cold rows use
the elapsed time between creation and final write of the redirected wrapper
log. Other rows use elapsed wall time around `build-fw.ps1`. Object counts
include the asset assembly when it ran. The FORCE row also includes initial
default pack generation, about two seconds.

| Build or change | Time (s) | Objects |
|---|---:|---:|
| Product SIV, cold FORCE serial | 218.0 | 562 |
| Product SIV, cold incremental build with `-j28` | 86.2 | 562 |
| Product SIV, unchanged | 17.0 | 0 |
| Touch `platform/cc35xx/st7789_math.c` | 41.9 | 1 |
| Touch `config/lv_conf.h` | 96.6 | 496 |
| Touch `common/sys_metrics.h` | 42.2 | 4 |
| Flip `CC35_HSM_BLOCKING=0` to `1` | 42.3 | 2 |
| Return `CC35_HSM_BLOCKING` to `0` | 42.0 | 2 |
| Switch to SIV lite B 0.1.0.0, cold | 79.4 | 520 |
| Switch back to SIV product | 17.3 | 0 |

The LVGL config touch rebuilt 483 LVGL objects and 13 dependent firmware
objects. The HSM flip rebuilt `main_app.obj` and `siv_hsm.obj`. Both the cold
and unchanged lite builds reported five generated/SDK warnings and zero
project warnings.

These are `-Unsigned` runs, so the table covers configuration, compile and
link. The normal signed build invokes the staged Toolbox executable, which
could not be run for this task under the no-copy-and-run constraint. Repeat
the same commands on the other PC to measure its build times.

The product runs use `-MakeVariables CC35_SIV_OTA=1`. The lite run adds
`CC35_OTA_LITE=1 OTA_LITE_VARIANT=B VERSION=0.1.0.0` to that assignment string.
The common-header touch uses the same file as the content check. Changing
`SYS_FRAME_DROP_US` from 50000 to 50001 changes the loadable ELF bytes.
Reverting it restores the serial FORCE build's loadable bytes at commit
`140ea9d`.

**Signed builds on master (Claude, 2026-11-27, same PC, merge `6eef309`):**

| Build or change | Time (s) | Objects | Result |
|---|---:|---:|---|
| Product SIV, `-Clean`, signed | 149 | 562 | 0 project warnings. The audit stops on the accepted 64 KiB headroom exception |
| Product SIV, unchanged | 17 | 0 | Signed image byte-identical (not re-signed) |
| Touch `platform/cc35xx/fan.c` | 66 | 1 | Unsigned image byte-identical. The signed image differs only in its last 70 bytes |
| Flip `CC35_HSM_BLOCKING` to 1, then back to 0 | 64 / 66 | 2 / 2 | The image changes, then matches again apart from the signature |
| Default product after SIV | 96 | 554 | Audit passes |
| Lite B 0.1.0.0, then unchanged | 131 / 18 | — | Audit passes, 0 project warnings |

Signing isn't deterministic: each run of the Toolbox signer writes a
different 70-byte signature at the end of `primary_vendor_image.sign.bin`.
To compare builds, use `primary_vendor_image.unsign.bin` or the loadable
ELF bytes. Most of the 64–66 s for a one-file change is relink plus
signing.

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

Paths with spaces (this repo lives under `...\OneDrive - TEXAS INSTRUMENTS\...`) work: `build-fw.ps1` runs make from the
repo root and every path make sees is repo-relative (`REPO_DIR := .`, `BUILD_DIR := build/fw`, `LV_CONF_PATH`
`"config/lv_conf.h"`); absolute paths only appear for `C:/ti` tools and inside quoted command arguments. `TEMP`/`TMP`
are exported absolute (the frozen Toolbox needs that). Checkouts without spaces build the same way.

Working command (python3 and ffmpeg must be reachable, `python` on PATH is 2.7, so put `C:\python3` first):

```
$env:PATH = 'C:\python3;C:\dev	oolsfmpegfmpeg-9.1-essentials_buildin;' + $env:PATH
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables "TICLANG_ARMCOMPILER=C:/ti/ti-cgt-armllvm_release GMAKE=C:/ti/ccs2110/ccs/utils/bin/gmake.exe"
```

A full build recompiles every object (FORCE rules) and takes about 25 minutes on this PC.

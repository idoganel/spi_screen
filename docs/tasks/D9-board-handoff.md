# D9 board handoff

Use LaunchPad #2X (XDS110 `LS4205DO`), COM17 at 115200 8N1, and the
4 MiB IS25WJ032F plus 8 MiB stacked PSRAM. This procedure erases the current
lite image, its OTA flash layout, saved Wi-Fi profile and stored assets.
Review [the Toolbox layout issue](../software-limitations.md#19-toolbox-programming-leaves-stale-slots-when-the-flash-layout-changes-board-confirmed)
before programming. Wire LCD RES to BP.6 and the fan as documented.
[Fan wiring and diagnostics](../hardware.md#delta-efc0812db-fan)

## 1. Prepare the bundles and containers

```powershell
powershell -ExecutionPolicy Bypass -File scripts/check.ps1
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -Clean -MakeVariables CC35_SIV_OTA=1
powershell -ExecutionPolicy Bypass -File scripts/memmap.ps1 -Variant d9-product-siv
$image = 'build/fw/toolbox/primary_vendor_image.sign.bin'
python -B tools/bench_containers.py $image
$siv = 'build/bench/containers/verify-product.siv'
python -B tools/siv_push.py $siv --verify --dry-run
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -Serial LS4205DO -DryRun
```

Expect `CHECK PASS`, zero project compiler warnings, and a signed bundle
and map. The existing audit rejects the product SIV test image's headroom
below 64 KiB. The board owner must accept that test-image exception before
programming this build. Expect four containers under
`build/bench/containers/`, including the full signed product. Smaller
payloads are byte prefixes encrypted with the public demo key and 4,096-byte
chunks. The generator uses Python `cryptography` when available and the
locally built C SIV helper from `check.ps1` otherwise. Verify authenticates records without interpreting a TI firmware
manifest. Install interprets the manifest and is reserved for the full signed
lite images. Expect the dry run to show the wire byte count and chunk count.

## 2. Erase the OTA layout and program the product

Close the UART terminal. Use the Toolbox staged by the build and the
product geometry below. The product erase omits `--enable_ota`.

```powershell
$tb = (Resolve-Path 'build/fw/toolbox-runtime/simplelink-wifi-toolbox.exe').Path
$temp = (Resolve-Path 'build/fw/temp').Path
$device = @('--temp_dir', $temp, 'programmer', '-i', 'XDS110', '-param1', 'LS4205DO')
& $tb @device full_flash_erase --flash_type IS25WJ032F --activation_type sdk_example_key --psram_type STACKED_PSRAM_AP_8M
if ($LASTEXITCODE) { throw 'Product layout erase failed' }
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -Serial LS4205DO
if ($LASTEXITCODE) { throw 'Product programming failed' }
python -B tools/console.py COM17 1 'BENCH INFO' 'OTA RATE'
```

Expect a successful erase and program, boot lines `SPI SCREEN`,
`LCD INIT OK` and `FAN INIT OK`, then
`BENCH build=… variant=product-siv spi_hz=40000000` and
`OTA RATE rate_cap=250`. Record the actual SPI clock in the report.

## 3. Join Tira and check tach

```powershell
python -B tools/wifi.py --port COM17 --credentials build/wifi-tira.json join
$ip = '<IPv4 from WIFI UP>'
python -B tools/console.py COM17 1.5 'FAN 50' 'FAN STATUS' 'FAN CHECK' 'FAN 0'
```

Expect `WIFI UP ip=…` on Tira, `FAN OK duty=50%`, and a nonzero tach
period and RPM for a running fan. `FAN CHECK` should report nonzero edges
and a capture/pad ratio near 1.0. Record both RPM values. At 50% duty,
compare the physical GPIO18 PWM frequency against the printed nominal
25,000 Hz. With no edges, inspect the pull-up, common ground and J18
before taking the benchmark. If a factor-of-two ratio persists with an
idle board, capture `FAN DIAG` and the scope trace. The last command should
return `FAN OK duty=0%`.

## 4. Run the matrix and size sweep

```powershell
python -B tools/benchrun.py --port COM17 --ip $ip --siv $siv --image $image --out build/bench/d9-matrix
python -B tools/benchrun.py --port COM17 --ip $ip --image $image --out build/bench/d9-sizes --sizes build/bench/containers/verify-300000.siv build/bench/containers/verify-700000.siv build/bench/containers/verify-1300000.siv $siv
python -B tools/ota_extrapolate.py build/bench/d9-sizes/summary.json --out build/bench/d9-sizes/ota-extrapolation.md
```

The matrix takes about 15–17 minutes. The fan curve takes about a minute.
Each of the 24 measured runs includes a 4 s settle and a 30 s load
window, with extra time to finish a play or verify already in flight.
The eight size-sweep runs take about five minutes. Allow **20–23 minutes**
for the two bench commands, plus firmware preparation, programming and
Wi-Fi join. The extrapolation runs offline in seconds.

Expect `BENCH complete`, one CSV per run and `summary.json` plus
`report.md` in each output directory. Check the worst row per scenario,
cap and size, and read the named failed criteria. Check FAN CHECK at 50%
and 100%, T1/T2 play/verify overlap, T2 audio coverage, heap and stack
minima, LCD timeouts and SPI errors. B3 leaves the last frame on the LCD
while refreshes are paused. On completion the runner sets the fan to 0%
and stops audio. Playback is a finite one-clip command. A stuck console
causes a bounded failure with recent lines and any unconfirmed cleanup
commands.

Compare B3 against O1a's 321 KB/s uncapped and 246 KB/s at cap 250.
To reproduce also the 124 KB/s at cap 125, run B3 with
`--scenarios B3 --caps 125 --siv $siv` and a new output directory.
To repeat with the full PSRAM clip, generate
`python -B tools/assetpack.py testpack build/assets-test.bin` and add
`--pack build/assets-test.bin` to the matrix command. This replaces the
built-in 0.2 s clip with a 5 s clip. The runner stages the pack once and
checks the `ASSET LIST` PSRAM entry. Allow a few seconds for the final clip.
[Historical board numbers](../board-day1-results.md)

## 5. Restore the lite image for the OTA demo

Use a signed, audited lite image as in the O1b2 handoff. Keep the product's
staged Toolbox. The lite erase restores OTA geometry and clears the
profile again.

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables 'CC35_OTA_LITE=1 CC35_SIV_OTA=1 OTA_LITE_VARIANT=B VERSION=0.1.0.0'
powershell -ExecutionPolicy Bypass -File scripts/flash-ota-lite.ps1 -Version 0.1.0.0 -Variant B -DryRun
$liteTemp = (Resolve-Path 'build/ota-lite/0.1.0.0/B/temp').Path
$liteDevice = @('--temp_dir', $liteTemp, 'programmer', '-i', 'XDS110', '-param1', 'LS4205DO')
& $tb @liteDevice full_flash_erase --flash_type IS25WJ032F --enable_ota --activation_type sdk_example_key --psram_type STACKED_PSRAM_AP_8M
if ($LASTEXITCODE) { throw 'Lite layout erase failed' }
powershell -ExecutionPolicy Bypass -File scripts/flash-ota-lite.ps1 -Version 0.1.0.0 -Variant B
python -B tools/console.py COM17 1 'SYS VERSION' 'OTA RATE'
```

Expect a successful OTA-layout erase and program, `SYS VERSION 0.1.0.0`
and `OTA RATE rate_cap=250`. Rejoin Tira and follow the install, reboot
and trial actions in the [O1b2 board handoff](O1b2-board-handoff.md).

# D9b board handoff

Use #2X with the product flash layout, XDS110 `LS4205DO` and the
application UART `COM17` at 115,200 baud. If the board currently runs the
lite layout, follow the product-layout transition in the
[D9 board handoff](D9-board-handoff.md) first.

## Build, flash and join

```powershell
powershell -ExecutionPolicy Bypass -File scripts/check.ps1
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables 'CC35_SIV_OTA=1'
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -Serial LS4205DO
python -B tools/console.py COM17 2 'BENCH INFO'
python -B tools/wifi.py --port COM17 --credentials build/wifi-tira.json join
python -B tools/assetpack.py testpack build/assets-test.bin
python -B tools/bench_containers.py build/fw/toolbox/primary_vendor_image.sign.bin --out build/bench/d9b-payload
```

Expect zero project warnings and a signed bundle. For this SIV product
test build, proceed on the known audit result
`AssertionError: Signed app headroom below 64 KiB`. Stop if another
build or placement check fails. Flash should report success. Join should
return `WIFI UP` with IP, RSSI and channel. Reuse the same
`verify-product.siv` and asset pack in each comparison step.

## Check one measured play

Set the IP to the address shown by the join. Stage the 5 s synthetic
clip, then keep the terminal open only for this command.

```powershell
$ip = '<IPv4 from WIFI UP>'
python -B tools/packpush.py $ip build/assets-test.bin
python -B tools/console.py COM17 7 'BENCH INFO' 'ASSET SRC psram' 'SYS RESET' 'TRACE RESET' 'TRACE ON' 'ASSET PLAY v_motion' 'TRACE OFF' 'SYS CPU' 'TRACE DUMP'
```

Expect `BENCH ... variant=product-siv hsm=polling prio=shared`,
`TRACE OK` for reset/on/off and `ASSET PLAY ... frames=150 periods=149`
with the gap statistics at the end of the line. A healthy B2-style
play is near 33.3 ms per gap with few or zero over 50 ms and zero
over 66,667 µs. Expect a `SYS CPU task=sys_log ... pct=…` row and a
`TRACE BEGIN`, checksummed `TRACE DATA` lines and `TRACE END`.

## Run V1 → V3 → V1

Close the UART terminal. To preview the commands, append `--dry-run`.
The live runner builds, flashes, waits for boot and retries Wi-Fi join
for each step.

```powershell
python -B tools/bench_ab.py --session d9b-v1-v3-v1 --serial LS4205DO --port COM17 --credentials build/wifi-tira.json --variant 'V1=CC35_SIV_OTA=1' --variant 'V3=CC35_SIV_OTA=1 CC35_MEDIA_PRIO=1' --order V1 V3 V1 --scenarios B2 T1 T2 --caps 250 --runs 1 --window 20 --siv build/bench/d9b-payload/verify-product.siv --pack build/assets-test.bin
python -B tools/bench_compare.py build/bench/d9b-v1-v3-v1/01-V1 build/bench/d9b-v1-v3-v1/02-V3 build/bench/d9b-v1-v3-v1/03-V1 --out build/bench/d9b-v1-v3-v1/head-to-head.md
```

In each step, expect `BENCH INFO` to match `shared`, `media`, then
`shared`, all with `hsm=polling`. Check for one play/telemetry CSV and
one trace CSV per scenario, plus `summary.json` and `report.md`. The
head-to-head table should mark repeated V1 and show the first-to-last
spread. Compare dropped frames, p1 FPS and RSSI between those V1 steps
before reading the V3 difference.

Allow **8–12 minutes** for the smoke check and three-step run with a
warm build, stable Wi-Fi and one run per scenario. A cold host and
signed firmware build can add several minutes. The nine scenario
windows total three minutes before settling, in-flight tails and dumps.

## Measure logger cost under load

For the priority change, use a pre-D9b V1 build and D9b V1 on the same
board and Wi-Fi link. In each, run a matched 30 s uncapped B3
verify-only window with `LV PAUSE`, `FAN 0` and `SYS LOG 1000`,
starting from `SYS RESET`. Use the same verify container for both
and keep requests back to back. At the end, issue `SYS LOG off`,
`SYS CPU` and `FAN STATS` before any reset. Record the `sys_log`
percentage, number of periodic SYS rows and fan samples. D9b should
retain about 30 periodic SYS rows and 300 fan samples, adjusted for
the actual window and final transfer tail. For trace overhead, repeat
the D9b run with tracing on and compare task percentages and OTA
rates. Then repeat one loaded video run with tracing on and off to
compare gap distributions.

# O1a board handoff

Use board #2X, XDS110 `LS4205DO`, and application UART `COM17` at 115200 8N1.
The current board image uses the SIV demo's OTA layout. The switch back to
the product layout erases saved assets and Wi-Fi settings.

## Build and program

Run from the repository root. Build both fresh signed files and confirm the
product build's placement and 64 KiB signed-image headroom audit passes before
programming. The signed demo image supplies a second test payload.
The offline estimate puts the product 3,920 B below that floor. If the
signed audit confirms it, reclaim space from the opt-in built-in pack and
rebuild before erasing the board. [O1a map comparison](../memory-map.md#o1a-wi-fi-verification)

```powershell
powershell -ExecutionPolicy Bypass -File scripts/check.ps1
powershell -ExecutionPolicy Bypass -File scripts/build-siv.ps1 -Version 0.1.0.0
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables CC35_SIV_OTA=1
powershell -ExecutionPolicy Bypass -File scripts/memmap.ps1 -Variant o1a-wifi

$product = 'build/fw/toolbox/primary_vendor_image.sign.bin'
$demo = 'build/siv/0.1.0.0/toolbox/primary_vendor_image.sign.bin'
python -B tools/siv_pack.py encrypt $product build/o1a-product.siv --demo-key --chunk 4096
python -B tools/siv_pack.py encrypt $demo build/o1a-demo.siv --demo-key --chunk 4096
python -B tools/siv_pack.py info build/o1a-product.siv
python -B tools/siv_pack.py info build/o1a-demo.siv
python -B tools/siv_push.py build/o1a-product.siv --verify --dry-run
```

Expect `CHECK PASS`, a passing firmware placement audit, then
`SIV encrypt OK` for both files and `chunk_bytes=4096` in each info result.
Record `plaintext_bytes` and `chunks` for comparison with the board. Close
the serial terminal before the Toolbox and host serial commands. Run
`full_flash_erase` with the product geometry and omit `--enable_ota` as
required by the layout change. [Toolbox layout issue](../software-limitations.md#19-toolbox-programming-leaves-stale-slots-when-the-flash-layout-changes-board-confirmed)

```powershell
$tb = '.\build\fw\toolbox-runtime\simplelink-wifi-toolbox.exe'
& $tb programmer -i XDS110 -param1 LS4205DO full_flash_erase --flash_type IS25WJ032F --activation_type sdk_example_key --psram_type STACKED_PSRAM_AP_8M
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -Serial LS4205DO -DryRun
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -Serial LS4205DO
python -B tools/console.py COM17 1 'OTA STATUS'
python -B tools/wifi.py --port COM17 join
python -B tools/wifi.py --port COM17 status
```

Wait for a successful erase before flashing. Expect the `SPI SCREEN` boot
banner, `OTA STATUS active=0 rate_cap=0 ... last=null`, an `HTTP READY port=80`
line after Wi-Fi starts and a `WIFI UP` IPv4 address. The reviewer uses the
existing `tools/wifi.py` credential configuration. Join before starting audio.

## Throughput, display and audio

Set `$ip` to the IPv4 address shown on the board. Run this block for each
condition below. It makes three transfers at each cap for each image, for 54
transfers total. Start a fresh tone for each request in the audio condition.

```powershell
$ip = '<board IPv4 address>'
foreach ($file in @('build/o1a-product.siv', 'build/o1a-demo.siv')) {
    foreach ($rate in @(0, 250, 125)) {
        foreach ($run in 1..3) {
            Write-Host "$file rate=$rate run=$run"
            python -B tools/siv_push.py $ip $file --verify --rate $rate
            if ($LASTEXITCODE -ne 0) { throw 'Verify failed. Save OTA STATUS and the console log.' }
        }
    }
}
```

1. **Idle.** Send `LV DEMO off`, `AUDIO STOP`, `OTA RATE 0`, `LCD TIMEOUTS`,
   and `OTA STATUS`. Run the matrix and read `OTA STATUS` during a product
   transfer to check that the console stays responsive.
2. **Sweep.** Send `LV DEMO sweep`, `LV STATS`, and `LCD TIMEOUTS`. Repeat the
   matrix. Sample `LV STATS` during each transfer and record FPS. Compare
   `LCD TIMEOUTS` before and after each run. The demo file may finish before a
   manual poll, so capture serial telemetry while each request runs.
3. **Audio.** Send `LV DEMO off`. Before each request send `AUDIO TONE 1000
   60000`, then `AUDIO STATUS`. Verify the file while the tone runs. Read
   `AUDIO STATUS` again and record underrun, recovery and error deltas. Send
   `AUDIO STOP` before the next tone. A DAC is optional for the counters.

Expect HTTP 200 and a single matching `OTA DATA verify` line for every request.
Expect `ok=true`, `reason=none`, and the `chunks` and `bytes` reported by
`siv_pack.py info`. `rate_cap` must be `0`, `250` or `125` as requested. Check
that uncapped verification reaches about 125 KB/s or more and compare the
cap rows to the protection they give the display and audio. A cap is an
upper bound on wire reads, and reported `kb_s` uses plaintext. Expect no new
LCD timeouts or audio underruns. At the end of the matrix, record both stack
watermarks from `OTA STATUS` and require at least 1 KiB free on each stack.

For each rep record `kb_s / fps / new LCD timeouts / new audio underruns`.
Keep the complete JSON and matching serial output with the table.

| Image | Condition | Cap KB/s | Rep 1 | Rep 2 | Rep 3 |
|---|---|---:|---|---|---|
| Product | Idle | 0 | | | |
| Product | Idle | 250 | | | |
| Product | Idle | 125 | | | |
| Product | Sweep | 0 | | | |
| Product | Sweep | 250 | | | |
| Product | Sweep | 125 | | | |
| Product | Audio | 0 | | | |
| Product | Audio | 250 | | | |
| Product | Audio | 125 | | | |
| SIV demo | Idle | 0 | | | |
| SIV demo | Idle | 250 | | | |
| SIV demo | Idle | 125 | | | |
| SIV demo | Sweep | 0 | | | |
| SIV demo | Sweep | 250 | | | |
| SIV demo | Sweep | 125 | | | |
| SIV demo | Audio | 0 | | | |
| SIV demo | Audio | 250 | | | |
| SIV demo | Audio | 125 | | | |

## Rejection and recovery

```powershell
python -B tools/siv_pack.py corrupt build/o1a-product.siv build/o1a-bad-tag.siv --flip v --index 1
python -B tools/siv_pack.py corrupt build/o1a-product.siv build/o1a-bad-header.siv --flip header
python -B tools/siv_pack.py corrupt build/o1a-product.siv build/o1a-short.siv --truncate 1
python -B tools/siv_pack.py encrypt $demo build/o1a-chunk8.siv --demo-key --chunk 8192
foreach ($file in @('o1a-bad-tag', 'o1a-bad-header', 'o1a-short', 'o1a-chunk8')) {
    python -B tools/siv_push.py $ip "build/$file.siv" --verify
    if ($LASTEXITCODE -eq 0) { throw "Unexpected success for $file" }
    python -B tools/siv_push.py $ip build/o1a-demo.siv --verify
    if ($LASTEXITCODE -ne 0) { throw "Verifier failed to recover after $file" }
}
```

| Case | Expected | Observed |
|---|---|---|
| Tag bit changed in chunk 1 | 422, `reason=tag chunks=1` | |
| File ID bit changed in header | 422, `reason=tag chunks=0` | |
| One byte truncated, shorter Content-Length | 422, `reason=container chunks=0` | |
| Valid 8 KiB container | 422, `reason=chunk chunks=0` | |
| Second request during a verify | 409, `reason=busy`, first request completes | |
| Verify during asset upload or video | 409, `reason=busy` | |
| Body stalls for 10 s | 408, `reason=timeout`, next valid request succeeds | |

For concurrent verification, start the first command in one PowerShell and
send the second from another once `OTA STATUS` reports `active=1`.

```powershell
python -B tools/siv_push.py $ip build/o1a-product.siv --verify --rate 40
# While it runs, in a second shell with the same $ip value:
python -B tools/siv_push.py $ip build/o1a-demo.siv --verify
```

Repeat the second command during `ASSET PLAY v_motion 100` from the console.
To hold `POST /pack` open long enough to test 409, send the built-in pack
with `curl.exe --limit-rate 4k --data-binary '@build/assets-short.bin'
"http://$ip/pack"` in the first shell. Wait until some body bytes have been
sent before trying verify. For a stalled body, send headers and one byte
with an explicit board IPv4 address:

```powershell
@'
import http.client, sys
c = http.client.HTTPConnection(sys.argv[1], timeout=15)
c.putrequest('POST', '/ota/verify')
c.putheader('Content-Length', '100')
c.endheaders()
c.send(b'S')
r = c.getresponse()
print(r.status, r.read().decode())
c.close()
'@ | python -B - $ip
python -B tools/siv_push.py $ip build/o1a-demo.siv --verify
```

Check the console for `active=0` after each failure and record each positive
retry. Leave the product image on board #2X. Finish with `LV DEMO off`,
`AUDIO STOP`, and `OTA RATE 0`.

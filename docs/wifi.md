# A3 station Wi-Fi and PSRAM asset uploads

## Budget before porting

The A2 baseline leaves about 11 KiB DTCM and 266 KiB DMEM. The reference
Wi-Fi-only image needs a 326,640-byte RTOS arena plus an 80,095-byte lwIP
arena; these cannot both be added to DMEM. Use the reference combined-image
placement (also used by TI's ET network_terminal): a 327,680-byte shared
RTOS/malloc arena in PSRAM, with all DMA storage retained internally.
This fits without reducing the 64 KiB LVGL pool or the asset frame buffers.
Dynamic task stacks below are included in the RTOS arena, not added to it.

| Reservation | Bytes | Placement |
|---|---:|---|
| RTOS/shared malloc heap | 327,680 | PSRAM top 320 KiB |
| Wi-Fi control stack | 8,192 | RTOS heap |
| HTTP worker stack | 8,192 | RTOS heap |
| lwIP TCP/IP stack | 16,384 | RTOS heap |
| SDK CME stack | 7,424 | RTOS heap |
| SDK transport stack | 4,096 | RTOS heap |
| Console stack | 4,096 | RTOS heap |
| Idle / timer stacks | 512 each | Static DTCM (SDK generated) |
| lwIP heap (80,000 + allocator/alignment) | 80,095 | DMEM |
| HIF staging | 16,384 | DMEM |
| Ethernet TX staging | 1,536 | DMEM |
| HTTP receive chunk | 1,460 | DMEM |
| Pack status snapshot / HTTP response | 40,000 / 41,024 | DMEM, CPU only |
| LVGL pool / static stack | 65,536 / 12,288 | DMEM, unchanged |
| Asset animation / still | 43,200 each | DMEM, unchanged |
| Display ping-pong | 32,640 each pair | DTCM 8-bit / DMEM 16-bit |
| Retained-pack header + pack reservation (P1) | 64 + 8,056,768 | PSRAM 0x60001000..0x607b0000 |
| Boot scratch | 4,096 | PSRAM page zero, never used |

Runtime allocator/stack minima and radio throughput require review on board
#2X; static fit alone does not establish runtime headroom.

## Measured memory and flash (linker maps, offline)

Region usage from `python tools/memmap.py --map <wifi0 map> --variant wifi0
--map <wifi1 map> --variant wifi1` (or `scripts/memmap.ps1 -Variant wifi1` once
that script is merged), on the 1,464,598-byte standard test pack. Bytes.

| Region | Size | Wi-Fi off used / free | Wi-Fi on used / free |
|---|---:|---:|---:|
| DTCM (0x20000000, 160 MHz) | 65,535 | 54,528 / 11,007 | 50,625 / 14,910 |
| DRAM/DMEM (0x28000db0, 80 MHz) | 520,784 | 256,416 / 264,368 | 465,789 / 54,995 |
| PSRAM (0x60000000) | 8,388,608 | 8,388,608 / 0 | 8,388,608 / 0 |
| FLASH app slot (0x14002400) | 3,116,032 | 1,932,304 / 1,183,728 | 3,079,508 / 36,524 |
| CRAM (ramfunc) | 32,768 | 14,072 / 18,696 | 14,072 / 18,696 |

PSRAM is fully allocated by the linker in both builds, but the split differs:
Wi-Fi off = 4,096 B boot scratch + 64 B retained header + 8,384,448 B pack; Wi-Fi on = 4,096 B boot
scratch + 64 B header + 8,056,768 B pack + 327,680 B RTOS/malloc heap (before P1 the
pack was 64 B larger and there was no header). Wi-Fi on moves the
FreeRTOS heap (16,384 B) out of DTCM into PSRAM, which is why DTCM free *grows*
by 3.9 KB. The signed image is 1,939,004 B (off) and 3,086,196 B (on) in a
3,117,056 B generated slot, leaving 30,860 B of signed-slot headroom.

Wi-Fi-on DMEM additions, from the map: `.wifi_ram` 177,213 B (lwIP heap 80,095,
HTTP response 41,024, pack snapshot 40,000, SDK driver/stack state about 14 KB,
our Wi-Fi/HTTP state about 1.4 KB), `.internalRAM` HIF staging 16,384 B, and
about 8 KB more SDK `.internalRAM.bss` (`ti_drivers_config`). The 64 KiB LVGL
pool, the 91,024-byte asset buffers and the display bands did not move or
shrink, so no shrinking step from the task's order was needed. Free DMEM at
link time is 54,995 B.

### Flash budget

The Wi-Fi SDK libraries (lwIP, supplicant, host driver, mbedTLS, BLE glue
pulled in by the stack) add about 1.15 MB of flash: SDK/network `.text`
862,946 B and `.rodata` 204,904 B. The full 1,464,598-byte embedded test pack
(`ASSET_PACK` default) **still fits**, with only 36,524 B free in the app slot
(98.8 % used). Because the margin is so thin, any future firmware growth must
first shrink the embedded pack: build with `ASSET_PACK=<smaller.bin>` (for
example `python tools/assetpack.py testpack build/assets-short.bin --short`,
0.2 s clips) and rely on Wi-Fi upload for large video packs. `CC35_WIFI=0`
has 1.18 MB free.

## Build and join (reviewer only)

`CC35_WIFI=1` is the default; `CC35_WIFI=0` retains offline A2 playback and
the original 8,384,512-byte pack reservation/16,384-byte RTOS heap. Both
variants use the same board #2X ET/IS25WJ032F image configuration and DMA
assignments (SPI 0/1, UART 2/3). Channel 11 belongs exclusively to HIF.

```powershell
powershell -ExecutionPolicy Bypass -File scripts/check.ps1 -Clean
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -Clean -MakeVariables CC35_WIFI=0
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -Clean -MakeVariables CC35_WIFI=1
# Hardware starts here; these commands were not run during implementation.
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -Serial LS4205DO
python tools/wifi.py --port COM17 --credentials secrets/wifi.json join
python tools/wifi.py --port COM17 status
python tools/wifi.py --port COM17 stats
```

Close the serial terminal before running the join tool. It alone reads the
operator's existing credential file. No credentials are compiled in or written
to flash. The file may be one object with `ssid`, `password`, `security` fields,
or an object with an ordered `networks` array of those objects. The tool tries
each in order with a complete LEAVE between attempts, and requires local
pyserial. Security names are OPEN, WPA2 and WPA3. No examples contain owner
credentials. Errors never relay JSON/serial exception text.

At boot expect `SPI SCREEN A3`, normal LCD/LV initialization and the Wi-Fi
command help. No radio starts until JOIN. The first JOIN starts lwIP and
`HTTP READY port=80`, then returns `WIFI UP ip=<address> rssi=<signed dBm>
channel=<n> uptime_ms=<n> heap_free=<bytes> heap_min=<bytes> reason=0` after
association/DHCP. STATUS/STATS also print `WIFI STATS rx_packets=... rx_bytes=...
rx_failed=... lwip_free=... lwip_min=... pbuf_used=... pbuf_max=... pbuf_avail=...`
and `WIFI HIF bounce_cpu=1 secure_calls=0 reads=... writes=... errors=... max_us=...`.
`WIFI STACK wifi_free_min=.../8192 http_free_min=.../8192` reports the two
worker stack high-water margins on demand; require at least 1024 B each.
Statistics are cached once per second for HTTP; explicit STATUS refreshes them.
PBUF pools use malloc inside the 80 KB lwIP arena: pbuf_avail is an SDK counter,
not a separate fixed pool/free-byte budget. `lwip_min` is arena bytes minus
lifetime peak use. Runtime heap free/minimum covers SDK objects, dynamic stacks,
queues and the C allocator, not LVGL's separate pool or linker tail space.

The human console accepts `WIFI JOIN <ssid> <password>` for WPA2 (SSID without
spaces; password may contain spaces). Prefer the tool for UTF-8/spaces and
OPEN/WPA3: its compatible wire form is
`WIFI JOIN <OPEN|WPA2|WPA3> <ssid_hex> <password_hex>`. The console does not
echo input, clears the entire line after use/overflow and after five seconds
of incomplete input, and erases parsed credential storage after the connect
call. SDK Report/syslog and libc stdout/stderr are discarded before they can
print authentication material. Local terminal echo should also be off.
`WIFI LEAVE` returns `WIFI LEFT`; later STATUS reports DOWN. Reset requires a
new JOIN. No profiles, setup AP, saved settings or automatic reconnect exist.

The SDK's world-wide domain omits channels 12/13. Role-up retains the proven
**EU indoor** setting (`EUI`), BOTH band selection and WPA2's
`WLAN_SEC_TYPE_WPA_WPA2` mapping. Power save is set to ACTIVE after joining.
The reference guest router needed **client isolation disabled** before the PC
could ARP/reach the board. JOIN/DHCP success alone does not prove HTTP reachability.

## HTTP and ownership

| Endpoint | Request / response |
|---|---|
| `POST /pack` | Raw pack body with one decimal Content-Length, 32..8,056,768 bytes; 200 after CRC/validation (the pack is then also committed to the retained PSRAM header, so it survives `RESET`), 413 above capacity, 411 without length, 422 invalid pack/CRC, 400 short body/timeout/invalid request |
| `GET /status` | 200 JSON: `wifi`, `pack` (`source`, `psram_valid`, `restored` and `seq` (P1: pack came back after a soft reset, upload sequence), `bytes`, `capacity`, `entries`), `uploading`, `last_upload` |
| `POST /play?id=<id>[&loops=n]` | VIDEO queued to console/player, or ANIM selected and `LV SCENE assets` queued; 202 immediately, 404 unknown/unsupported entry, 409 busy/full queue; loops 1..1000, default 1 |
| `POST /asset/stop` | PS1, **demo image only** (the default product has no flash headroom for it; it answers 404 there): stops a running `ASSET PLAY` (video-only or A/V) at the next frame boundary. 200 `{"ok":true,"playing":0\|1}`, where `playing` says whether a play was running. Never waits for the player. No query or body. `python -B tools/packpush.py <IP> --stop` or `packpush.stop(ip)` |

**Stopping a play (PS1).** `ASSET PLAY` runs on the console task, so a long
`ASSET PLAY v_real 1000` blocks console commands until it ends. `POST /asset/stop`
sets a request that both play loops check at every frame boundary (the same place
they check for an upload). The play ends within one frame; an A/V play then ramps
the audio to silence and drains the I2S ring, about 70 ms at 22.05 kHz, so the
stream ends with no click. The result line carries `interrupted=1 reason=stop`
(`reason=upload` for an upload; `interrupted=0` and no reason otherwise; the
video-only `ASSET PLAY` line gains these fields only on the demo image). The
request is cleared when the next play starts, so a stop that arrives before a
queued play has started is lost (answer `playing:0`; send it again). The UART has
no equivalent: its driver has no receive hook, and the console task is the one
that is busy, so Ctrl-C is not handled.

Entry metadata is `id`, numeric `type` (VIDEO=1, ANIM=2, IMAGE=3), `frames`,
`fps_num`, `fps_den`, `playable`. IDs preserve case; IMAGE is listed but cannot
be started with /play. ANIM must fit the existing 43,200-byte retained buffer.
Queries accept only pack-ID characters (ASCII alphanumerics, `_`, `-`); unknown,
duplicate and malformed query fields fail. Headers are bounded at 2048 bytes.
Transfer-Encoding, Expect/100-continue, pipelining and nonempty /play or /status
bodies are rejected. Each response has Content-Length, no-store and close.

Success: `{"ok":true,"bytes":1464598,"crc32":"<eight hex digits>",
"entries":4,"kb_s":<decimal KB/s>}`. The CRC is the **pack header CRC**
(whole pack with its CRC field zeroed), not the UART loader's raw transport CRC.
Rate includes reception and validation, excludes waiting for display ownership.
An error returns `{"ok":false,"reason":"..."}`; failed uploads also record
received byte count in last_upload. CRC protects corruption, not sender identity;
this is a trusted-LAN service without authentication/TLS.

Path: lwIP's internal pbuf/netconn storage -> one 1460-byte internal CPU chunk
-> bounded cursor `memcpy` into the pack region. No full-body RAM buffer exists.
`asset_service` is a four-request queue. Only the console owner invokes the
player and LVGL pause/reply barrier. HTTP BEGIN queues a pause, drains DMA,
invalidates PSRAM and selects flash **before** any write. HTTP completion queues
full `asset_pack_open` validation (whole-pack and per-entry CRCs plus metadata
and descriptor bounds). Only success publishes/selects PSRAM. A bad CRC, short
connection, inactivity timeout or malformed body leaves PSRAM invalid, flash
selected, and the previous paused/running LVGL state restored. UART LOAD/COPY
and LV commands are refused while upload owns the region. There are no flash
writes, reboot handoffs, persistent slots or retained PSRAM validity across reset.

VIDEO playing when an upload arrives stops at a complete frame boundary;
the final DMA drains before BEGIN runs. LVGL remains paused for the upload and
validation, then returns to its prior run/pause state with a recreated asset
scene if needed. Queued plays may be cancelled by a new upload. Connected idle
Wi-Fi and GET /status do not pause VIDEO or LVGL. If the new pack has no
supported ANIM, the existing assets-scene fallback selects the fan scene.
The single HTTP worker serves
one connection at a time (backlog 1); status/other requests wait behind an upload.
An inactive client has a 5-second read/send limit; headers have a 10-second
total limit and an upload a 300-second total reception limit. It does not block
the lwIP core while waiting for console/SDK work.

The RTOS heap/task buffers may be in PSRAM, so the SDK HIF source is compiled
read-only with its XMEM bounce calls redirected to the reference CPU adapters.
HIF host DMA still uses the **16 KiB internal staging buffer** and channel 11.
This avoids reference chip-limit #1's secure-uDMA, interrupt-masked PSRAM bounce;
SPI1 still sends only internal DTCM 8-bit or DMEM 16-bit buffers. Other HIF/SDK
critical sections and CPU/bus contention can still increase late frames.
There is no claim that radio-time playback retains its A2 timing until measured.

## Reviewer measurements and failure checks

Use the same local standard pack generated by build-fw. Generate detailed15
using the ffmpeg/assetpack commands in [assets.md](assets.md#a2-board-playback-offline-implemented-board-measurements-pending).
The documented file is 4,385,242 B, `mandel15`, 75 frames at 15 FPS.

Replace `<IP>` with WIFI UP's actual address:

```powershell
python -B tools/packpush.py --selftest
python -B tools/packpush.py <IP> build/assets-test.bin --play v_motion
python -B tools/packpush.py <IP> build/detailed15.bin --play mandel15
python -B tools/packpush.py <IP> build/assets-test.bin --play a_icon
```

Each push prints board JSON and `host_kb_s=...`, optional 202 queued JSON,
then /status with PSRAM source/validity and entries. Record rates for both packs
and compare the 4.4 MB UART baseline **53 KB/s**. No Wi-Fi throughput is predicted.
For CRC rejection use a separate local copy of a pack with a changed payload
and send it with an HTTP client: packpush refuses locally corrupt files before
sending. Stop a valid upload halfway: after five seconds without incoming data,
expect last_upload failure and PSRAM false; `ASSET SRC psram` must refuse, while
flash LIST/PLAY and a subsequent valid push must recover. Also send a declared
length above capacity (413, no PSRAM invalidation) and omit length (411).

After re-uploading the standard pack, with one serial terminal at 115200:

```text
WIFI STATUS
ASSET SRC psram
ASSET PLAY v_motion 3
WIFI STATS
LV SCENE fan
LV PERF 0
LV DEMO realistic
LV BENCH 10
MEM
```

First run with no HTTP client (joined idle). Repeat the VIDEO command while a
second PC terminal runs:

```powershell
python -B tools/packpush.py <IP> --polls 200 --interval 0.1
```

Record ASSET PLAY's `achieved_fps`, `late`, `decode_us_avg/max`,
`spi_wait_us/frame`, `sent_bytes/frame`, `elapsed_us`, `errors` for both loads.
Source target is 30 FPS, 450 frames for three loops; timing must be positive,
errors=0, and actual late counts must be recorded. For detailed15 expect 75
frames per loop at target 15 FPS. Check no torn bands/colors/trails if a panel
is attached. During a long `ASSET PLAY v_motion 100`, start a push from the PC:
expect an orderly early PLAY result, followed by upload success with no decode
of overwritten PSRAM. Test a_icon /play selection creates the LVGL asset scene.

`LV BENCH 10` prints six fan rows (sweep/realistic x three modes), including
`idle_pct`, `task_busy_pct`, render/wait times and errors. Record the joined
idle values against A2/F2b. Require LVGL errors=0, pool high-water below 65536,
LVGL stack minimum >=1024 B, positive lwIP/RTOS minima (target >=32768 B RTOS
lifetime minimum), HIF secure_calls/errors=0 and no sustained heap decline over
repeated upload/play/status/leave/rejoin. Record console, Wi-Fi and HTTP stack
headroom during board review; static build fit cannot substitute for these.

## Offline verification

Host CTests cover split headers at every boundary/one byte at a time, numeric
overflow, missing/duplicate/oversized lengths, malformed queries, bounded cursor
canaries/short bodies/CRC failures and credential erasure. A fake socket adapter
executes production web.c with split bodies, short sends, cancellation, status,
play and stalled-send cleanup. `packpush.py --selftest` uses only an ephemeral
127.0.0.1 fake HTTP server; the Wi-Fi tool uses a fake UART. No owner credential
file, hardware, probe, serial port or LAN service is accessed in these tests.
The firmware audit checks both variants' pack bounds, heap separation, HIF/
lwIP placement, all explicit internalRAM inputs, DMA channels and signed slot.

## Board results (2026-11-18, board #2X, guest network `Tira`, ch 12)

`python tools/wifi.py --port COM17 --credentials secrets/wifi.json join` →
`WIFI UP ip=10.100.102.28 rssi=-15 channel=12 ... heap_free=146952 heap_min=142456 reason=0`.
The PC reached the board directly (guest client isolation is off).

| Test | Result |
|---|---|
| `packpush.py` test pack (1,464,598 B) | **484 KB/s** board-side (468 host), CRC ok, 4 entries, `psram_valid=true` |
| `packpush.py` detailed pack `mandel15` (4,385,242 B) | **463 KB/s** (UART was 53 KB/s), CRC ok |
| `ASSET PLAY mandel15` (PSRAM, 15 FPS), Wi-Fi up | 14.999 FPS, late 0, decode 26.7 ms avg / 28.9 max (25.9 ms without Wi-Fi), errors 0 |
| `ASSET PLAY v_motion 3` (PSRAM, 30 FPS, 450 frames), Wi-Fi idle | 29.999 FPS, late 0, decode 10.5 ms avg / 12.6 max, errors 0 |
| same, while the PC polls `GET /status` every 100 ms (250/250 answered) | 29.999 FPS, late 0, decode 11.2 ms avg / **17.4 max**, errors 0 |
| `LV BENCH 10` fan, Wi-Fi up | sweep dtcm8s 60.8 FPS / idle 31%; **realistic dtcm8s 50.9 FPS, render 4.57 ms, idle 72%** (77% without Wi-Fi) |
| `POST /pack` with `Content-Length: 99999999` | 413; previous pack stays valid |
| `POST /pack` without `Content-Length` | 411; previous pack stays valid |

Runtime headroom after the uploads: RTOS heap min 135,184 B free, Wi-Fi task
stack min free 6,104/8,192, HTTP task 5,024/8,192, console 1,712/4,096,
lwIP min free 23,968 B, HIF bounce max 2,240 µs, 0 HIF errors, DMEM free
54,979 B, DTCM free 14,910 B.

Not yet tried on the board: stalled/aborted upload mid-body and a corrupted
pack (422) — both covered by host tests.

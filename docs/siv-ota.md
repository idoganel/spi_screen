# AES-SIV OTA

The demo runs on board #2X with IS25WJ032F 4 MiB flash and 8 MiB stacked PSRAM. It uses the XDS110 UART, HSM AES-CMAC and AES-CTR, and TI PSA FWU. The normal SPI Screen firmware uses a different flash map. Follow the [SIV2 board handoff](tasks/SIV2-board-handoff.md) before programming.

## Wi-Fi verification in the product image

`CC35_SIV_OTA=1` adds `POST /ota/verify[?rate=<KB/s>]` to the existing service
on port 80. It requires `CC35_WIFI=1`. Use a separate build for the standalone
`CC35_HSM_I2S_TEST=1` workload. The product keeps its single-slot flash layout. The HTTP worker
consumes the 64-byte SIV2 header and one 4,096-byte record at a time. It checks
the declared length against the header and verifies each complete `V || C`
record immediately. The last record may be shorter. The largest accepted
plaintext is 1,806,336 bytes, which gives up to 1,813,456 bytes on the wire.
The parser rejects surplus data within the declared body and checks for bytes
already queued behind it before reporting success. Each session wipes its
header, tag, record workspace and socket scratch. A peer that supplies no body
data for 10 seconds times out. A busy HTTP worker, a pending PSRAM pack write,
or missing Wi-Fi association yields HTTP 409. Video playback can start and
continue during product verification. The video reader and the HSM use their
own workspaces, and verify performs no flash or pack writes.

The worker uses the existing priority-1 HTTP stack of 8 KiB. A separate
priority-1 acceptor with a 3 KiB DMEM stack can return 409 while the worker is
busy. `OTA STATUS` reports active state, the default cap, the last transfer,
the linker's DMEM footprint and both stack watermarks. The HSM uses two 4 KiB
bounce arrays, with one additional 4 KiB record buffer. See the map comparison
for the exact budget and board handoff for the stack measurement. [Memory map](memory-map.md#o1a-wi-fi-verification)

The product and lite images boot at a 250 decimal KB/s request-body cap.
`OTA RATE 0` makes subsequent requests uncapped. `OTA RATE 125` changes the
default for subsequent requests. `?rate=0` overrides it for one request.
A token bucket accrues credit
from the RTC microsecond counter and sleeps on FreeRTOS ticks before reading,
letting TCP apply backpressure. The JSON result and `OTA DATA verify` console
record share the same numbers. `bytes` counts authenticated plaintext and
`kb_s` is that byte count divided by elapsed time. `ms_recv` includes pacing,
and `ms_crypto` and `slowest_chunk_us` include elapsed time inside verification.
Product verify also reports `stalls`, the number of chunk verification
calls exceeding 33,333 µs.

Wi-Fi verify checks the SIV2 structure and every record tag with the public
RFC 5297 demo key. Its scope excludes TI signature checks, version policy,
installation, and FWU or fuse operations. A valid container can be replayed,
and anyone with the public key can generate one. See the ordered board test
for throughput, display FPS, LCD timeouts and I2S underruns. [O1a board handoff](tasks/O1a-board-handoff.md)

Per 4 KiB chunk, verify does the following:
1. Receives the sealed record `V(16) || C` over HTTP. lwIP TCP runs on the
   CPU-bounce Wi-Fi HIF.
2. Waits on the token-bucket rate cap.
3. Copies the record into the DMEM HSM bounce buffer.
4. Decrypts C with HSM AES-CTR under key 2, using V as the IV.
5. Runs S2V, an HSM AES-CMAC under key 1, over AD0 (header), AD1 (index and
   final flag) and the recovered plaintext.
6. Compares the result with V and wipes the plaintext.

The data passes through the HSM twice, and nothing is written. Measured speeds, CPU
load and the reasons verify slows video (polling HSM drivers and an
equal-priority worker) are in
[benchmark experiments](benchmark-experiments.md).

## Wi-Fi installation in the lite image

Build with `CC35_OTA_LITE=1 CC35_SIV_OTA=1 OTA_LITE_VARIANT=B` and a
major-zero `VERSION`. The combined build uses the demo's FWU adapter and
the same SIV2 engine as UART. The product build with only `CC35_SIV_OTA=1`
continues to verify. Variant B updates the version, Wi-Fi/IP, OTA state and
progress display up to four times a second.

| Request | Result |
|---|---|
| `POST /ota/verify[?rate=KB/s]` | Authenticate a 4 KiB-chunk SIV2 stream, without invoking FWU |
| `POST /ota/install[?rate=KB/s]` | Authenticate and write the inactive slot, then return `staged:true` |
| `GET /ota/status` | Inspect both physical slots, running slot, trial and accept eligibility, progress, rate cap and last result |
| `POST /ota/accept` | Allow the running trial to become primary on OTA reboot, provided the previous primary has the same major |
| `POST /ota/reject` | Schedule rollback of the running trial on OTA reboot |
| `POST /ota/reboot` | Apply a staged install or a pending accept/reject, replying HTTP 202 before reset |

Run `python -B tools/siv_push.py <IPv4> <image.siv> --install --rate 125`.
The corresponding controls are `--status`, `--accept`, `--reject` and
`--reboot` with the IPv4 address alone. Use `OTA STATUS`, `OTA ACCEPT`,
`OTA REJECT`, `OTA REBOOT` and `OTA RATE [KB/s]` on UART. A busy
transfer or pending reboot yields HTTP 409 for conflicting requests.
Status stays readable while a transfer runs. A trial never auto-accepts.
The Python uploader uses a 120-second socket timeout, including during
the erase stall. The board starts its next 10-second read-idle interval
after the erase returns. The board-side token bucket paces the body reads.

The signed-file budget is 1,552,404 B. The installer checks file extent,
chunk size, slot capacity, current major and strictly newer version
before transfer-time PSA calls. It checks the manifest after the first
authenticated tag and authenticates each record in the same DMEM
workspace before handing plaintext to PSA. It finishes and stages only
after the final authenticated record and exact body length. A transfer
interruption triggers cancel/clean after start. If a peer disconnects
during erase, the worker checks link and socket state before the first
write, and also checks the remaining stream and connection before
staging. TCP can expose buffered bytes before a queued close.

The SDK's `psa_fwu_clean` erases an unprepared slot as part of the
adapter's start sequence. Audio drains before the sequence, preserving
the tone source and playback position, and resumes before data writes.
The same pause covers cleanup erases. `ms_start` includes the erase,
`max_write_us` is the RTC elapsed time of the longest PSA write call
and bounds the interrupt-masked portion, and `data_kb_s` excludes
`ms_start`. `slowest_chunk_us` includes that chunk's FWU work.
The two saved-profile sectors at `0x0db000..0x0dcfff` lie outside both
vendor slot erase ranges. Boot reads the same profile whether slot 1 or
2 is running. The layout audit checks both slot ranges and the profile
partition. [Flash geometry](memory-map.md#o1b-lite-ota-on-4-mib)

| Metric | Offline evidence | Board #2X |
|---|---|---|
| Signed variant B, all three versions | 1,331,832 B each with 220,572 B slot headroom | board pending |
| Verified-write order and complete-body staging | Fake FWU and 1,000 random HTTP partitions | board pending |
| Abort during erase or partial chunk | Fake FWU cancel/clean, zeroed buffers and successful retry | board pending |
| Start time in a 1,556,480 B slot | About 9.7 s estimated from Day 2 UART erase | board pending |
| Data KB/s at caps 0, 250 and 125 | Fake-clock pacing and 65 s fake-server erase stall | board pending |
| Longest 4 KiB PSA write, audio underruns and refresh FPS | RTC timing, audio drain and LVGL counters built in | board pending |
| Trial rejoin, commit, reject and unchanged fuse values | Generated layout and vendor-only commit audit | board pending |

Run the transfers, compare fuses and capture the board measurements in
order. [O1b2 board handoff](tasks/O1b2-board-handoff.md)

## 16 MB product install (O1c)

The full product (LVGL UI, LVGL demos, video with audio, live fan screen) installs over Wi-Fi when it is built for
the 16 MB Winbond W25Q12PW (1.8 V) that replaces the LaunchPad's IS25WJ032F on 2026-11-29. The routes, state
machine, SIV2 authentication, same-major and downgrade guards, trial/accept/reject and the audio pause during the
slot erase are the lite image's code, compiled into the product (`CC35_OTA_INSTALL`, set by the makefile). Nothing
is forked: `common/ota/siv_ota.c`, `platform/cc35xx/ota/ota_verify.c`, `firmware/siv_demo/app/siv_fwu.c`, the
adapted `psa_fwu.c` and `assets/asset_http.c` serve both images. The 4 MB default product and lite variant B are
unchanged (same signed sizes as before this task).

### Build variables

| Variable | Meaning |
|---|---|
| `CC35_FLASH_MB=4` (default) | 4 MB IS25WJ032F, non-OTA product map. Unchanged. |
| `CC35_FLASH_MB=16` | W25Q12PW, Toolbox OTA map, install routes. Forces `CC35_SIV_OTA=1`, rejects `CC35_OTA_LITE=1`. Builds into `build/mb16/<VERSION>`. |
| `VERSION=0.m.r.b` | Vendor image version (default `0.3.0.0`). Major must be 0 ([software-limitations #20](software-limitations.md#20-bl2-refuses-vendor-images-with-major-version--0-rollback-off-fuses-0)). |
| `CC35_NVS_KB=128` | Toolbox NVS area (unused: nothing links NVOCMP). The 4 MB value. |
| `CC35_DEMO=1` | With `CC35_FLASH_MB=16` this is the demo preset: demos, video, audio, live fan, install. |

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables "CC35_DEMO=1 CC35_FLASH_MB=16 VERSION=0.3.0.0"
powershell -ExecutionPolicy Bypass -File scripts/build-16mb-demo.ps1          # 0.3.0.0 + 0.4.0.0, .siv files, tampered copy
powershell -ExecutionPolicy Bypass -File scripts/flash-16mb.ps1 -Version 0.3.0.0 -DryRun
```

### Flash map

Derived from the Toolbox `Mem_cfg` rules by `tools/mb16_layout.py` (`python -B tools/mb16_layout.py` prints the
table) and checked against the SysConfig and Toolbox output by `fw_audit.py --mb16` on every build (generated C
map, Toolbox discovery data and boot sector):

| Region | Start | Bytes | How |
|---|---:|---:|---|
| Boot sector | `0x000000` | 8,192 | fixed |
| BL2 (TI bootloader) 1 | `0x002000` | 417,792 | 400 KB (TI default) + 32 B + one sector, rounded to sectors |
| BL2 2 | `0x068000` | 417,792 | OTA mirrors slot 1 |
| WSOC (wireless firmware) 1 | `0x0ce000` | 466,944 | 450 KB (TI default), same rule |
| WSOC 2 | `0x140000` | 466,944 | mirror |
| Storage manifest | `0x1b2000` | 4,096 | one sector |
| Vendor-specific = asset store (P2) | `0x1b3000` | 1,310,720 | 1,280 KB, same size as on 4 MB; in front of both slots |
| NVOCMP NVS | `0x2f3000` | 131,072 | 128 KB, unused |
| Key storage | `0x313000` | 40,960 | 40 KB (TI default) |
| **Vendor image 1** | `0x31d000` | **6,754,304** | 6,588 KB app payload + 2 sectors |
| Vendor BL3 1 | `0x98e000` | 0 | not used |
| **Vendor image 2** | `0x98e000` | **6,754,304** | equal to slot 1 |
| Vendor BL3 2 | `0xfff000` | 0 | not used |
| Unallocated sector | `0xfff000` | 4,096 | end of flash |

The vendor slot is `floor(((16 MiB - boot region - protected storage) / 2 - 8 KiB) / 4 KiB) * 4 KiB`, capped by
`Mem_cfg` at 8 MB (`CACHEABLE_CODE`). Here that is 6,588 KB (6.43 MiB, under the owner's 8 MB code limit) after the
TI images (1,777,664 B) and the 1,486,848 B storage group. With TI's own 16 MB defaults (no asset store, NVS
1,020 KB) the same rule gives TI's 6,784 KB (`tests/fw/test_mb16_layout.py`). The signed-file budget per slot is the
slot minus the 4 KiB PSA prefix plus 20 header bytes: 6,750,228 B. BL2 and WSOC stay at TI's defaults on purpose:
the shrunk 160/256 KB slots of the 4 MB lite image were needed for space there, not here. The asset store is where
the product keeps it today, now at `0x1b3000`; `asset_flash_store.c` validates the new addresses before it writes
anything, and no slot erase reaches it (the audit checks every pair of regions for overlap). The 8 MiB stacked
PSRAM type is unchanged.

### What the image does

- `POST /ota/erase` (16 MB product only) erases the inactive slot through the install's own preparation
  (`siv_fwu_prepare_slot`: cancel a half-written slot, then `psa_fwu_clean`), pausing audio like an install. It
  replies only when the erase returns, `{"ok":true,"erased":true,"ms_erase":N}`, so the PC waits up to 120 s.
  The route guard is the install's: `busy` during a transfer, `reboot_pending` with a staged image, `trial` in a trial
  (the inactive slot is then the rollback image), plus `busy` while a pack upload is pending. The slot ends
  `READY`, so the next install reports `ms_start=0`. `siv_push.py --erase <ip>` sends it.
- `POST /ota/verify|install`, `GET /ota/status`, `POST /ota/accept|reject|reboot` and
  `OTA STATUS|ACCEPT|REJECT|REBOOT|RATE` as in the lite image. `siv_push.py` and the panel use the same JSON. Verify
  results also carry `stalls`.
- Install refuses while a PSRAM pack upload is pending (`busy`) and reads the running version from the image itself
  (`CC35_IMAGE_VERSION` = `VERSION`), exactly like lite.
- The HTTP acceptor answers `GET /ota/status` while the worker is busy (its stack is 4 KiB here, 3 KiB in lite).
- `BENCH INFO` shows `ota=install flash_mb=16 version=<v>` (`ota=verify flash_mb=4` on the 4 MB SIV builds, nothing
  on the default product). The boot banner prints `flash=W25Q12PW`, `SPI SCREEN version=<v> flash_mb=16`, and
  `OTA TRIAL version=<v>` when a trial boots.
- During the slot erase the audio is paused (O1b2), the A/V player cannot start audio until the erase ends, and
  video stalls on the frozen audio clock. On the W25Q12PW the whole-slot erase takes 17 s (board #2X, 2026-12-04),
  so the picture holds for 17 s. An install into a slot erased beforehand writes with no visible disturbance
  ([chip-limits #14](chip-limits.md#14-whole-slot-erase-stops-the-video-for-17-s-o1c)).
  `siv_push.py` waits up to 120 s per socket operation.
- The product does not save Wi-Fi credentials (the lite image's `WIFI SAVE` profile is not in the product): join
  again with `WIFI JOIN`, `tools/wifi.py` or the panel after every reboot.

### Numbers (demo preset, `VERSION=0.3.0.0`)

| Item | Value |
|---|---:|
| Signed image | 1,773,696 B |
| Signed-file budget / headroom | 6,750,228 B / 4,976,532 B (floor 65,536 B) |
| FLASH used / free | 1,767,008 B / 4,978,080 B |
| DMEM used / free | 500,541 B / 20,211 B (floor 16,384 B) |
| DTCM used / free | 55,421 B / 10,114 B |
| `.ota_ram` | 17,792 B |
| 4 MB demo preset for comparison (HEAD) | signed 1,764,036 B, FLASH used 1,757,348 B, DMEM 495,805 B used / 24,947 B free, DTCM 53,577 B |

Install adds 4,736 B DMEM, 1,844 B DTCM and 9,660 B signed flash over the 4 MB demo preset, including the
acceptor's extra KiB and the 1,216-byte `OTA STATUS` reply. The per-region tables are in
[memory-map.md](memory-map.md#o1c-16-mb-product-install).

### Board procedure

See [the O1c board handoff](tasks/O1c-board-handoff.md): erase, flash 0.3.0.0, install 0.4.0.0, trial, rollback,
accept, tampered file, fuse comparison.

## SIV2 container

RFC 5297 `AEAD_AES_SIV_CMAC_256` splits the 32-byte key into two AES-128 keys. The first computes S2V using CMAC. The second runs CTR using the S2V tag with bits 31 and 63 cleared, counting from the right. Each chunk is `V(16) || C`. The plaintext is the byte-for-byte signed Toolbox `primary_vendor_image.sign.bin`.

All fields are little-endian. The file contains the fixed 64-byte header below followed by the declared number of chunks. Each chunk holds `N` plaintext bytes except the last, which holds 1 through `N`. The complete file length is exactly `64 + 16 * count + plaintext_bytes`. Software uses 64-bit arithmetic for that total and accepts the full nonzero `u32` plaintext length in the format. Install additionally checks the actual destination slot capacity.

| Offset | Field |
|---:|---|
| 0 | Four magic bytes `SIV2` |
| 4 | `u16` header length, 64 |
| 6 | `u16` flags, zero |
| 8 | `u32` plaintext bytes, nonzero |
| 12 | `u32` chunk size `N`, 4,096, 8,192 or 16,384 |
| 16 | `u32` chunk count, exactly `ceil(plaintext_bytes / N)` |
| 20 | Version as `u8` major, `u8` minor, `u16` revision, `u32` build |
| 28 | `u32` reserved, zero |
| 32 | 16-byte random file ID |
| 48 | 16-byte ASCII product `cc35-siv-demo`, NUL padded |

Each message has two associated data strings in order. AD0 is all 64 wire header bytes. AD1 is the zero-based `u32` index, a byte set to 1 only on the final chunk, and three zero bytes. An otherwise valid chunk moved or copied into another position fails its tag. The size, count, chunk size and final marker bind the end. Truncation and extension fail the declared size or prevent completion at the exact final record. A changed header or chunk size changes AD0 for every record. A fresh random file ID binds chunks to a particular encryption even when the product, version and plaintext match a prior file. The packer allows explicit file IDs for reproducible fixtures.

Authenticating a prefix proves only that prefix. Finish and install require the last tag and the exact end of the transfer. A replay of a complete authenticated container still authenticates. The install policy rejects older versions and any cross-major update. BL2 still verifies the ECDSA vendor signature. The public RFC demo key is for reproducibility. Anyone with it can decrypt or generate SIV containers, so production key provisioning and protected key handling remain open.

## Update and UART

```mermaid
flowchart LR
    A[Header frame] --> B[Parse and preflight]
    B --> C[Collect one sealed chunk in DMEM]
    C --> D[Disable UART RX and authenticate]
    D -->|Verify| E[Wipe]
    D -->|Install| F[Chunk zero checks manifest and starts FWU]
    F --> G[Write authenticated data to the inactive slot]
    G --> E
    E --> H[Enable UART RX then ACK]
    H -->|Next chunk| C
    H -->|All chunks and EOF| I[Finish and stage for trial]
    D -->|Failure| J[Wipe and cancel and clean after start]
```

`SIV UPDATE VERIFY <bytes> <header-crc32>` makes zero FWU calls. `SIV UPDATE INSTALL <bytes> <header-crc32>` checks product, slot capacity, running version and major before collecting chunk zero. FWU initialization only reads slot metadata. After the first tag verifies, the app validates the full manifest in chunk zero, including its version against the authenticated header. Only then can the engine prepare and start the inactive slot, pass the manifest to PSA, and write the remainder of chunk zero. The private in-place buffer can contain provisional plaintext during SIV recomputation. Only the verified bytes go to FWU and the buffer is wiped after use. Failure, timeout, and abort latch the session and invoke cancel and clean after a start attempt. A new header starts a new session.

The UART uses fixed 1,036-byte frames with magic `SV`, `u32` sequence, `u16` payload length, 1,024 bytes of zero-padded payload, and `u32` CRC32 of the preceding 1,032 bytes. The 64-byte header occupies frame zero on its own and must match the CRC in the ASCII command. The sender resets the payload boundary at the start of every sealed chunk and sends a zero-length EOF frame after the last chunk. `ACK k 0` acknowledges frame `k`. Status 1 requests retry at the expected sequence, 2 indicates a sequence mismatch, and 3 reports a duplicate of the immediately preceding frame. With status 3 the reported sequence is the next one expected.

The sender has only one frame outstanding. The device reads the entire boundary frame before disabling RX and DMA, then processes the chunk with the wire idle. It re-enables RX before acknowledging the frame. Erase masks interrupts internally, so ordering the ACK after RX enable is what keeps a conforming sender from losing bytes. A transport CRC error leaves the sequence and chunk offset unchanged. If an ACK disappears, the sender retransmits the exact frame at its deadline. The receiver matches the prior sequence and frame CRC, re-ACKs, and skips collection, HSM setup, and FWU. This also applies to the last frame of a chunk, where replay would otherwise repeat the same SIV CTR operation. The console caches the EOF result for replay after it returns to line-command mode. It repeats the verdict without staging a second time.

The sender allows 1 second per ordinary frame and 180 seconds at a header, chunk, or EOF boundary. On #2X the SDK allows up to 200 ms per erase-sector WIP wait. At 273 sectors the WIP budget is 54.6 seconds per full pass, including headroom in the sender deadline for a second pass on cleanup and the page writes. The next RX idle window is 185 seconds after a boundary to retain duplicate detection through a sender retry. Ordinary idle timeout is 15 seconds. A frame that is still incomplete after 500 ms, or fails its CRC, is discarded: the receiver reads until the line has been silent for 50 ms and requests a retry, so a lost byte cannot leave later frames misaligned. After abandonment the receiver cancels and cleans, flushes RX, and returns to the console. Start a new transfer after the failure. Sources are `XMEMWFF3.c:1321–1331,1354–1401` and `FlashWFF3.c:219–259` in the SDK.

`SIV DATA update` reports completed chunks and plaintext bytes, time spent receiving or waiting for frames, non-FWU chunk processing time dominated by crypto, FWU time including cleanup, slowest chunk processing, and start time including erase if needed. The hardware microsecond counter continues through interrupt masking. `SIV BENCH` retains the 48 primitive and streaming measurements and adds six SIV2 rows covering both backends at 4, 8 and 16 KiB. Each SIV2 measurement includes both AES keys and both associated data strings. Test data preparation is outside the timed section.

## Commit, slot state and fuses

`SIV ACCEPT` requires a running vendor TRIAL and a recognized previous primary of the same major. `SIV STATUS` reports accept eligibility and the reason when blocked. Accept schedules the stock TI request in RAM. `SIV REBOOT` writes the trial trailer, sets only the vendor scratchpad field, and resets. The same-major check on both install and accept follows TI's description of incrementing the major to program a rollback fuse. TI calls the request `OTA_COMMIT_AND_PROTECT`. Opaque BL2 executes it. The first board commit requires before/after comparison of all reported fuse values as specified in the handoff.

Source references for the policy and execution path:

- `firmware/siv_demo/app/siv_fwu.c:54–79,206–218,260–267` applies the size, version and trial checks. `firmware/siv_demo/core/siv_update.c` implements the same-major accept guard.
- `firmware/siv_demo/siv_demo.syscfg:24–33` keeps the example-key activation, all rollback flags false, fuse instruction update false and protected storage off. `firmware/siv_demo/audit_build.py:24–53` checks generated ActionReq and Toolbox settings. Toolbox 4.3.23 omits `rollback_protection` in its prebuilt settings. The example-key path defaults off, and the audit requires an absent fuse-update container and rejects explicit enabled settings. The flash script rechecks this policy.
- SDK `source/ti/utils/FWU/psa_fwu.c:1273–1310` sets the request in RAM. In generated `build/siv/1.0.0.0/sdk/psa_fwu.c:1256–1293` it can be set only for the running vendor trial. At `:1102–1157` the guard refuses any BL2, WSOC or BL3 request, writes the stock trial and RESET_COMMIT bits while rebooting the trial, assigns only `scratchpad.FIELD.VENDOR_IMAGE`, and calls `Power_reset`. No other component receives a commit.
- TI `docs/wifi_ble_uppermac/html/_sources/getting_started/otp_fuses.rst.txt:211–220` describes the major-version counter. TI `docs/wifi_ble_uppermac/html/_sources/cc35xx/ota.rst.txt:213–223,274–286` describes accept, reset, and the old slot reading FAILED. The app performs no HUK provisioning or protected storage operation.

### Slot trace from the generated source

Below, A and B are physical vendor slots 1 and 2. `psa_fwu.c` refers to the generated version. On a slot-2 boot the SDK uses the alternate XMEM mapping to swap logical windows while retaining the physical bases. The report picks the running component at `:452–470`, the XMEM handle at `:472–492`, and maps the alternate vendor windows at `:768–774`. Initialization sets the read-only reconciliation guard at `:1162–1204`. The write helper at `:383–401` suppresses primary and running slot writes, with the explicit trial commit trailer exception.

| Event | A | B | Source path through the adapter |
|---|---|---|---|
| Initial boot of 1.0.0.0 | Running primary, UPDATED | Inactive FAILED if erased, or READY after a successful clean | An erased primary trailer is reconstructed in RAM at `:598–625`. Loaded-slot state is derived at `:699–722`. |
| Trial of 1.1.0.0 | Previous primary, UPDATED in RAM | Running TRIAL | Successful VALIDATE makes the running image TRIAL at `:637–648`. A valid old image with an erased or previously committed trailer stays primary at `:707–716`. |
| ACCEPT and REBOOT | Old primary becomes inactive FAILED | Running primary, UPDATED | Commit trailer and vendor scratchpad at `:1129–1157`. The commit response makes B UPDATED at `:649–670`. A later ordinary boot recognizes B's valid image and commit trailer at `:598–610`, even if B's flash state still reads TRIAL. With no running trial, A is inactive and FAILED at `:699–722`. |
| ACCEPT followed by external reset without REBOOT | Running primary, UPDATED | Inactive FAILED | ACCEPT changed only process RAM at `:1256–1293`. There is no commit marker or scratchpad write. BL2 rolls back and the loaded trial, with or without a persisted TRIAL state, is reconciled as FAILED at `:699–722`. |
| Second update, 1.2.0.0, after B committed | Clean to READY, then WRITING, STAGED and TRIAL. Becomes primary UPDATED after commit | B remains primary through A's trial, becomes inactive FAILED on commit | App checks the old A slot is neither running nor primary and calls clean. `:404–415,1025–1052` allow the inactive FAILED slot to be erased and moved to READY. `:805–843` permit start from READY. B's retained commit marker lets the adapter identify B during the next trial. |
| Third update, same major, e.g. 1.3.0.0 | Remains primary through B's trial, then becomes inactive FAILED | Clean to READY, then update, trial and commit into B | Same checks with physical roles reversed. Neither the previous primary's RAM bookkeeping nor its persisted trailer prevents clean when the boot report places the newer committed primary in the other slot. |

## Memory and scale

HSM and DMA-facing memory is in DMEM. The HSM wrapper supplies aligned input and output bounce arrays for PSRAM, flash, unaligned or in-place inputs. The SysConfig HSM bounce sizes are zero. HSM firmware is already started by the TI boot chain when its clocks are enabled. The SDK app-side init queries it through the mailbox. A failed init or null AES handle prints `SIV HSM FAIL reason=hsm_init`, `aesctr_open` or `aescmac_open`.

The Toolbox OTA map places the two physical vendor slots at `0x1dd000` and `0x2ee000`, each 1,118,208 bytes. PSA maps signed file offset 20 to slot offset 4,096, giving a 1,114,132-byte signed-file budget. `build/siv/<version>/memory.json` audits both slot sizes and the linker regions.

| Build | Signed image | Slot headroom | Linked flash including 8 KiB reservation | DMEM | CRAM | DTCM | PSRAM |
|---|---:|---:|---:|---:|---:|---:|---:|
| SIV1 baseline 1.0.0.0 | 82,492 B | 1,031,640 B | 84,260 B | 140,710 B | 2,264 B | 0 B | 2,113,536 B |
| SIV2 1.0.0.0, 1.1.0.0, 1.2.0.0 | 78,988 B | 1,035,144 B | 80,756 B | 141,704 B | 2,264 B | 0 B | 16,384 B |
| SIV2 delta | −3,536 B | +3,536 B | −3,536 B | +994 B | 0 B | 0 B | −2,097,152 B |

The map places the 17,420-byte update section at `0x2801b660` in DMEM, covering one 16,384-byte chunk and one 1,036-byte frame. The tag, header, counters and update state are small fixed stack objects in DMEM. The reusable HSM workspace is 32,904 bytes at `0x2800b5d8`. The only PSRAM allocation is the 16,384-byte benchmark source at `0x60001000`. The audit checks both placement and its owning object.

For a 16 MB target the Toolbox-generated map determines the approximately 6.7 MB per vendor slot. The file format, UART and HSM workspaces, and PSA metadata bytes per slot stay constant. Raising slot capacity changes the available image length and worst-case erase latency. At 115,200 baud, 8N1, the 16 KiB setting uses seventeen 1,036-byte frames per full chunk. Including the ACK line, expect about 95 seconds per decimal MB on the wire before host scheduling, crypto, and flash. A 6.7 MB transfer is roughly 11 minutes of wire time. A larger-slot UART build must lengthen the boundary deadlines from the new erase budget. A faster transport needs equivalent backpressure or independently bounded buffering through masked flash operations, ordered authenticated records, and a repeatable acknowledgement after lost replies.

| Check | Offline | Board #2X |
|---|---|---|
| RFC vectors, chunk binding, fault injection and redo | Host tests | board pending |
| Constant buffer over a 6.7 MB image | Host software engine and fake FWU byte comparison | board pending |
| All three chunk sizes on signed 1.1.0.0 | File round trips | board pending |
| HSM timing, UART/flash timing and retransmission | Build map and fake transport | board pending |
| Commit, fuse comparison and successive slot reuse | Generated source trace | board pending |

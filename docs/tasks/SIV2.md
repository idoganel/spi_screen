# Task SIV2: Chunked AES-SIV OTA (no staging) and permanent ACCEPT

**Starting point:** latest commit. You run in a git worktree; you're the only agent editing it. Read first:

- `AGENTS.md`, `docs/siv-ota.md`, `docs/tasks/SIV1.md`, `docs/tasks/SIV1-board-handoff.md`
- `docs/chip-limits.md` (#1, #2, #3, #4, #8, #11), `docs/software-limitations.md` #16
- everything in `firmware/siv_demo/`, `tools/siv_*.py`, `scripts/build-siv.ps1`, `scripts/flash-siv.ps1`, `tests/fw/test_siv.c`, `tests/fw/test_siv_tools.py`
- SDK, read-only: `source/ti/utils/FWU/psa_fwu.{c,h}`, `docs/wifi_ble_uppermac/html/_sources/cc35xx/ota.rst.txt`, `docs/wifi_ble_uppermac/html/_sources/getting_started/otp_fuses.rst.txt`, `docs/WiFi-toolbox/html/_sources/WiFi-toolbox/programmer_cli_user_guide.rst.txt` (`get_fuse_data`), all under `C:/ti/simplelink_wifi_sdk_10_20_00_39/`

## Why

The owner confirmed RFC 5297 AES-SIV with a 32-byte key, chose a **chunked** file format, and approved enabling `SIV ACCEPT` (2026-11-25). Later updates will be several MB, on a TI board with 16 MB flash (a 16 MB OTA map gives about 6.7 MB per vendor slot). Such a file can't be staged in PSRAM next to the product UI, so RAM use must not depend on the file size.

Each chunk is its own SIV message: authenticate a chunk in internal RAM, then write it. **No unverified byte ever reaches flash.** The whole-file container and the two-pass PSRAM staging of SIV1 are replaced, not kept alongside.

## Boundaries

All SIV1 boundaries hold: no git writes, hardware, COM ports, flashing, probe or network; never open `secrets/`; `third_party/`, doom_cc35 and `C:/ti` are read-only; only the two vendor-image slots may be written, never the primary or running one; `firmware/cc35xx/`, `platform/`, `common/`, `ui/`, `assets/`, `config/`, `sim/` unchanged. Don't edit `docs/ROADMAP.md`.

**Fuses:**

- The only change from SIV1 is that the stock accept path (`psa_fwu_accept`, then `psa_fwu_request_reboot` with the vendor-image commit request) is now allowed. Never set a commit request for BL2, WSOC or BL3.
- Still forbidden: HUK provisioning, SPS, protected storage, any `*_rollback_enabled = true`, any fuse command of the Toolbox except the read-only `get_fuse_data` (documented for the owner, not run by you).
- Keep the cross-major refusal on install. Add the same check on accept: refuse with `reason=otp_major` unless the running trial image and the current primary image have the same major version.
- The build audit must fail if any rollback flag in `ActionReq` is not false, or if `rollback_protection` in the generated Toolbox settings is not off.

## Deliverables

### 1. Format `SIV2`: `core/siv_container.{c,h}` and `tools/siv_pack.py`

Little-endian, fixed 64-byte header, followed by the chunks:

| Offset | Field |
|---:|---|
| 0 | magic `SIV2` |
| 4 | `u16` header bytes, 64 |
| 6 | `u16` flags, 0 |
| 8 | `u32` plaintext bytes, nonzero |
| 12 | `u32` chunk bytes `N`: 4,096, 8,192 or 16,384 |
| 16 | `u32` chunk count, exactly `ceil(plaintext / N)` |
| 20 | version: `u8` major, `u8` minor, `u16` revision, `u32` build |
| 28 | `u32` reserved, 0 |
| 32 | 16-byte random file ID |
| 48 | 16-byte product, ASCII `cc35-siv-demo`, NUL padded |

Each chunk is `V(16) || C`; every chunk holds `N` bytes except the last, which holds the 1..N remaining bytes. Total file size is exactly `64 + 16 * count + plaintext`.

Associated data for **every** chunk: AD0 = all 64 header bytes; AD1 = 8 bytes: `u32` chunk index, `u8` final flag (1 only for the last chunk), three zero bytes. Same key for all chunks, plaintext is `primary_vendor_image.sign.bin` unchanged.

Document why this stops reordering, duplication, truncation, extension, mixing chunks of two files (including two encryptions of the same image), changed chunk size, and a header swap. Document what it does not do: the file ends are only proven at the last chunk, so nothing may be finished or installed before it.

The format limit is the `u32` fields and the slot capacity. No 2 MiB or PSRAM-based limit anywhere, host tools included; tools must stream from and to disk instead of loading the file.

`siv_pack.py encrypt|decrypt|info`: `--chunk` (default 16384), `--file-id` hex for reproducible tests (random by default), `--version` default from the signed manifest, `--key-hex`, `--key-file` or explicit `--demo-key`. Corruption helpers for tests: flip a bit in header, `V` or `C` of chunk k; swap two chunks; duplicate chunk k; drop the last chunk; truncate; append bytes; splice chunk k from a second container. `decrypt` writes to a temporary file and renames only after the last chunk verifies.

### 2. Portable update engine: `core/siv_update.{c,h}` (replaces `siv_install`)

- C11, standard library, no heap, one caller-owned `N`-byte buffer. `begin(header)`, `chunk(index, buf, len)`, `finish()`, `abort()`. State machine latches any failure; after one, every call fails until a new `begin`.
- Two modes: verify only (no flash calls at all) and install, through the existing FWU vtable.
- Install order: parse header and run the cheap checks (product, size against the slot, version against running, major) as an early reject; verify chunk 0; check the plaintext manifest against the **now authenticated** header, with the full existing validation; only then `start`; write chunk 0 after the manifest; then verify, write, next. After the last chunk: `finish`, `install`.
- Chunk 0 must contain the full manifest. Chunk order is strictly sequential. A missing last chunk, or `finish` early, fails.
- Any failure, host timeout or abort after `start`: `cancel` + `clean`, wipe the buffer. Failures before `start` make no FWU call that writes flash.
- Plaintext is in the buffer only between tag check and write, then wiped. A chunk whose tag fails is wiped without any write.

### 3. Target: streaming from UART

- Replace `SIV LOAD/VERIFY/INSTALL` with `SIV UPDATE VERIFY <bytes> <header-crc32>` and `SIV UPDATE INSTALL <bytes> <header-crc32>`. Keep the 1,036-byte framed stop-and-wait link with CRC and retry.
- A whole SIV chunk is collected in internal RAM, then RX is disabled, the chunk is verified and (install) written, RX is enabled again and only then the last frame of that chunk is acknowledged. The sender must not transmit while waiting for that acknowledgement, and its timeout must cover the worst-case erase and write. Show in the docs why no byte can be lost while interrupts are masked, including retransmission after a lost acknowledgement (no chunk may be processed twice, no nonce of the HSM state reused, sender and target must resynchronize).
- PSRAM isn't used by the update path at all. The only PSRAM use left is the benchmark source buffer. The audit checks this from the map and that the update buffers are in DMEM.
- Print at the end one `SIV DATA update` line with chunks, bytes, and milliseconds for UART, crypto and flash, the slowest single chunk, and the time of `start` (erase included).
- `SIV ACCEPT` runs the stock flow on a TRIAL image and reboots on `SIV REBOOT`, as `REJECT` does today. Adapt `prepare_build.py` so the generated `psa_fwu.c` lets only the vendor-image commit request through. Trace by reading, and write down with file:line, the state of both slots in the adapted code after: accept + reboot, accept without reboot then reset, a second update into the old primary slot, and a third one. The SIV1 adaptation keeps primary bookkeeping in RAM; prove that this doesn't block a later `start`/`clean` on the old slot after a commit (TI documents that the old slot reads FAILED), and fix it if it does.
- `SIV STATUS` also prints whether accept is possible and why not.
- `SIV BENCH` gains the chunked path: per chunk size (4/8/16 KiB), time per chunk of decrypt+verify including both key loads and the AD.

### 4. Host side

- `tools/siv_send.py`: streams the file from disk, `--verify` or `--install`, progress, `--dry-run`, `--corrupt-chunk`, `--stop-after <chunk>` (to test an interrupted host), no port without `--port`.
- Remove SIV1-format code and tests that have no use any more; keep all SIV primitive tests.

### 5. Tests (`tests/fw`, part of `check.ps1`)

- Parser: every header byte changed, every truncation of a small container, inconsistent count/size, overflow values close to `UINT32_MAX`.
- Engine with fake FWU recording every call: good path for 1, 2, 3 chunks, exact multiple of `N`, last chunk of 1 byte; every corruption of section 1 in both modes; failure injected in each FWU call; wrong call order; calls after failure; second update after a failure. For each assert the exact FWU call list: **no write before that chunk verified, no `start` before chunk 0 verified, no `finish`/`install` unless all chunks verified**.
- Constant memory: a generated 6.7 MB plaintext through the engine using one 16 KiB buffer (a fake fast FWU sink that hashes or compares the output). Keep it under 10 s.
- Python to C and C to Python interop on random files, including the spliced and reordered negatives, not skipped when `cryptography` is present.
- Fake-transport test of the sender and the frame protocol: lost ack, duplicate frame, corrupt frame, timeout in the middle of a chunk, stop after chunk k.
- Accept guard: pure function, tested for same major, different major, not in trial, reboot pending.

### 6. Docs

- Update `docs/siv-ota.md` (format, flow diagram, chunk security argument, memory numbers, accept and fuse section, 16 MB outlook: which RAM and flash numbers stay constant, that the slot size comes from the Toolbox map, update time estimate per MB at 115200 and what a faster transport needs). Keep "board pending" cells for anything not measured.
- Write `docs/tasks/SIV2-board-handoff.md` (replaces the SIV1 handoff; delete that file): build 1.0.0.0, 1.1.0.0 and 1.2.0.0, flash 1.0.0.0, KAT, BENCH, UPDATE VERIFY, UPDATE INSTALL, trial, reset without accept = rollback, reject = rollback, install again, then the accept test: **read `get_fuse_data` and save the output, accept + reboot, read it again and compare; stop and report on any difference in a fuse.** Then confirm 1.1.0.0 survives a reset and a power cycle, update on to 1.2.0.0 (the other slot) and accept it, negative cases, host interruption, power loss in the middle of install, restore of the normal image. Give the exact `get_fuse_data` command line and the fuses to compare (`FUSE_VENDOR_APPLICATION_ROLLBACK_PROTECTION_1/2` and the other rollback counters). Keep the warning that flashing the demo erases the asset pack and saved Wi-Fi settings.
- Update `docs/software-limitations.md` #16 (accept now allowed, under which guards) and `docs/chip-limits.md` if needed.

## Acceptance criteria

- [ ] `powershell -ExecutionPolicy Bypass -File scripts/check.ps1` passes, with no skipped test other than the interop test if `cryptography` is missing
- [ ] `scripts/build-siv.ps1` builds 1.0.0.0, 1.1.0.0 and 1.2.0.0 with 0 warnings in our files; sizes, DMEM and PSRAM reported against SIV1
- [ ] Update path uses no PSRAM; peak buffer use is independent of file size (map evidence)
- [ ] Round trip on the real signed 1.1.0.0 image at all three chunk sizes
- [ ] Commit request limited to the vendor image; audit of rollback settings fails when a flag is changed (tested with a fixture)
- [ ] Dry-run flash prints the expected command; `git diff --stat` shows only the SIV demo, its tools, scripts, tests and docs

If something in TI's flow blocks this, finish everything else, keep the build passing, and report the blocker. Do not work around signing, rollback or fuse settings.

## Final message format

1. Files added, changed, removed
2. Design choices and deviations
3. Fuse and commit evidence (file:line) and the slot-state trace
4. Numbers: image, RAM by region, test count, host timings
5. Commands run with results
6. Board test commands in order, with expected output
7. Risks, not verified, follow-ups

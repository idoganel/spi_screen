# Task SIV1: Standalone AES-128-SIV firmware OTA demo

**Starting point:** latest commit. You run in a git worktree; you're the only agent editing it. Read first:

- `AGENTS.md`, `docs/PLAN.md`, `docs/chip-limits.md` (#1, #3, #4, #8), `docs/software-limitations.md`
- `firmware/cc35xx/makefile`, `paths.mk`, `spi_screen.syscfg`, `cc35xx_freertos.cmd`, `stage-toolbox.ps1`, `app/main_app.c`
- `scripts/build-fw.ps1`, `scripts/flash.ps1`, `scripts/test-fw-host.ps1`, `tests/fw/`
- `tools/packload.py`, `tools/console.py` and the matching UART upload code in `platform/cc35xx/` (framing ideas to adapt)
- SDK, read-only, under `C:/ti/simplelink_wifi_sdk_10_20_00_39/`:
  - `source/ti/drivers/{AESCMAC,AESCTR}.h`, `aescmac/AESCMACXXF3.{c,h}`, `aesctr/AESCTRXXF3.{c,h}`, `cryptoutils/hsm/HSMXXF3.{c,h}`, `cryptoutils/cryptokey/CryptoKeyPlaintext.h`
  - `source/ti/drivers/.meta/{AESCMAC,AESCTR}.syscfg.js`, `.meta/cryptoutils/hsm/HSMWFF3.syscfg.js`
  - `source/ti/utils/FWU/psa_fwu.{c,h}`, `source/ti/drivers/net/wifi/wifi_platform/cc35xx/plat/otfde_driver.c`
  - `examples/rtos/LP_EM_CC35X1ET/demos/ota_example/` (`ota_fwu.c`, `ota_server.c`), `examples/rtos/LP_EM_CC35X1ET/drivers/psaAeadEncrypt/`
  - `docs/wifi_ble_uppermac/html/_sources/cc35xx/ota.rst.txt`, `security/hsm.rst.txt`, `security/otfde.rst.txt`
- Toolbox 4.3.23 memory configurator (`Mem_cfg.syscfg.js`) for `ota = true`

## Why

An external requirement, which the owner cannot change, says firmware updates arrive encrypted with **AES-128-SIV**. The CC35xx has no SIV mode: the HSM drivers give AES-CMAC and AES-CTR, and TI's OTA API (`psa_fwu_*`) takes a plaintext signed image. This demo proves the missing piece end to end, in its own small image.

**Algorithm (decided):** RFC 5297 AES-SIV, `AEAD_AES_SIV_CMAC_256`: a 32-byte key, `K1` (first 16 bytes) for S2V/CMAC and `K2` (last 16) for CTR. Output is `V (16 bytes) || C`. This is **not** AES-GCM-SIV (RFC 8452).

**Not decided:** the external party's file layout and associated data (AD). Keep everything that depends on it in one small module so it can be replaced.

## Boundaries

- No git writes. No hardware, COM ports, flashing, debug probe or network. Never open `secrets/`. `third_party/`, doom_cc35 and `C:/ti` are read-only.
- **Standalone:** all target code goes in a new `firmware/siv_demo/` (TI headers allowed there for this task). No LVGL, Wi-Fi, LCD, audio or asset code. Do not change `firmware/cc35xx/`, `platform/`, `common/`, `ui/`, `assets/`, `config/` or `sim/`. The normal image and `build/fw/` outputs must not change, except that `build/fw/toolbox-runtime` may be staged by the **unchanged** `firmware/cc35xx/stage-toolbox.ps1`.
- **Nothing may program fuses or OTP:**
  - never call `HSMXXF3_provisionHUK` or anything that reaches it; do not enable SPS (`sps.enableSPS`) or protected storage;
  - every `*_rollback_enabled` in `ActionReq` stays `false`; keep `activation_type`, `fuse_programming_instruction_update = false`, `flash_factory_reset = false` and the debug settings as in `spi_screen.syscfg`;
  - trace what `HSMXXF3_init`, `AESCTR_open`, `AESCMAC_open`, `psa_fwu_init`, `psa_fwu_accept` and `psa_fwu_request_reboot` do, and state in the final message, with file:line evidence, whether any of them can write OTP. If one can, stop before calling it and report.
- **Only the two vendor-image components** (`Vendor_Image_Slot_1/2`) may be written. Refuse BL2, WSOC and BL3 components in code, and refuse the primary slot.
- Follow AGENTS.md rule 9 (antivirus). Tests use fake data and the public RFC test keys only.

## Deliverables

### 1. Portable SIV core: `firmware/siv_demo/core/siv.{c,h}`

- C11, standard library only, no heap, prefix `siv_`. A context struct plus a small backend vtable: CMAC start/update/final, CTR start/update/final, abort.
- The streaming decrypt and verify API:
  - `siv_decrypt_begin(ctx, backend, key32, ad[], ad_len[], ad_count, v16, total_len)`
  - `siv_decrypt_update(ctx, in, out, len)` for any chunk length, including 1 byte
  - `siv_decrypt_final(ctx, out, &out_len)` returns OK only if the recomputed S2V equals `V`, using a constant-time compare
  - a one-shot encrypt, for tests and round trips on the target
- Details that must be right:
  - S2V with zero or more AD strings, zero-length AD strings and an empty plaintext. Reject more than 126 AD strings.
  - Last string: `>= 16` bytes uses `xorend`, `< 16` uses `dbl` + pad. Because `xorend` touches the last 16 bytes, CMAC input is held back so that between 16 and 31 bytes remain for the final call. The TI driver accepts only multiples of 16 bytes in `addData`.
  - The CTR start value is `V` with bits 31 and 63 (counted from the right) cleared.
  - Total length is checked against the sum of updates; extra or missing bytes fail.
  - On any error the context latches failed, wipes its state and never returns OK afterwards. Key material and intermediate blocks are wiped with a non-elidable wipe.
- Document the rule for callers: output of `siv_decrypt_update` is **unverified** until `siv_decrypt_final` returns OK.
- Software backend `core/siv_soft.{c,h}` with a small AES-128 for host tests and as the on-target comparison. State in a comment that it is not hardened against timing attacks and is not for production keys.

### 2. HSM backend: `firmware/siv_demo/siv_hsm.{c,h}`

- `AESCMAC` and `AESCTR` segmented operations in polling or blocking mode, keys as `CryptoKey_PLAINTEXT_HSM`, two separate keys and two open handles. CTR and CMAC calls interleave on the single HSM.
- All buffers handed to a driver are 4-byte aligned and in internal RAM (`.internalRAM` sections). The HSM cannot read PSRAM or flash; the caller copies with the CPU. Set the SysConfig bounce buffers to whatever the drivers require, and justify the sizes.
- Every driver return code is checked. Abort and cleanup release HSM assets on every error path (check with the driver source that an abandoned segmented operation does not leak an asset).
- Explain in the docs how the HSM firmware gets loaded on CC35xx and what the demo prints when `AESCTR_open` or `AESCMAC_open` returns NULL.

### 3. Demo container: `firmware/siv_demo/core/siv_container.{c,h}` and `tools/siv_pack.py`

- The only place that knows the file layout. Little-endian header: magic `SIV1`, header size, flags (0), plaintext length, AD count, AD lengths, then the AD bytes, then `V`, then `C`. The whole header before `V` is **also** the first AD string, so lengths and flags are authenticated. Then come the AD strings. Default AD strings: product ID `cc35-siv-demo` and the image version as `major.minor.revision.build` text.
- Strict parser: bounds and overflow checks on every field, maximum total size, reject unknown flags and trailing bytes.
- `siv_pack.py encrypt|decrypt|info`: uses Python `cryptography` (`AESSIV`), the plaintext is the Toolbox `primary_vendor_image.sign.bin` unchanged. Key from `--key-hex` or `--key-file`; `--demo-key` selects the built-in public demo key and must be given explicitly. No key is ever printed. Corruption options for tests: flip a bit in header, AD, `V` or `C`, and truncate.
- The demo key is a published constant, marked "PUBLIC DEMO KEY, NOT SECRET" in both places. Real key provisioning is out of scope; list it as an open item.

### 4. Standalone firmware: `firmware/siv_demo/`

- Own makefile, syscfg, linker file, `app/`, its own output directory `build/siv/` and its own script `scripts/build-siv.ps1` (same safety checks and own-file warning check as `build-fw.ps1`). Board #2X: `LP_EM_CC35X1ET`, `IS25WJ032F`, 4 MB, `STACKED_PSRAM_AP_8M`, **`ota = true`**, FreeRTOS, console on the XDS110 UART at 115200 using the same pins and DMA channels as `spi_screen.syscfg`. Reuse our linker fixes only where they apply (explain chip-limits #4 against the OTA slot size).
- The app version must be selectable, e.g. `-Version 1.0.0.0` / `-Version 1.1.0.0`, reaching both the signed image manifest and the boot banner, so that two different images can be built. Find the Toolbox setting that controls it. Keep each version's artifacts (`build/siv/<version>/`).
- Link `psa_fwu` without Wi-Fi if possible (compile the SDK's `psa_fwu.c` and `otfde_driver.c` directly if `FWU.a` drags in too much). Log any bypass in `docs/software-limitations.md`.
- Console (line based, every command ends in one parseable `SIV ... OK` or `SIV ... FAIL reason=<name>` line):
  - `SIV INFO`: version, build, HSM state, slot sizes, buffer addresses and which RAM they are in
  - `SIV KAT`: RFC 5297 A.1 and A.2, extra vectors from section 6, random round trips over lengths 0..100, 4095, 4096, 4097 and several chunk sizes, tamper cases (header, AD, `V`, `C`, truncated), each with **both** the HSM and software backends, and HSM and software results compared. Also prove that CTR and CMAC interleave correctly, and that a fresh operation works after an aborted one.
  - `SIV BENCH`: KB/s and CPU idle or busy time for HSM and software: CMAC only, CTR only, and SIV decrypt + verify, with 256, 1024, 4096 and 16384-byte chunks, over at least 256 KB, from internal RAM and from PSRAM (CPU copy to internal RAM included)
  - `SIV LOAD <bytes> <crc32>`: receive a container into PSRAM over UART with sequence numbers, CRC per chunk and retransmission (adapt packload). Never place it in PSRAM page 0 (chip-limits #2 / doom #13).
  - `SIV VERIFY`: first pass over the staged ciphertext, decrypting in internal RAM chunks, output discarded and wiped. Flash is not touched.
  - `SIV INSTALL`: re-verify as above, **then** a second decryption pass into the inactive vendor slot with `psa_fwu_start` / `psa_fwu_write`, keeping the CMAC running. Only if the second pass also verifies: `psa_fwu_finish`, `psa_fwu_install`. Any failure: `psa_fwu_cancel` + `psa_fwu_clean`. Check the plaintext manifest size and that the AD version equals the manifest version before `psa_fwu_start`.
  - `SIV STATUS`, `SIV REBOOT`, `SIV ACCEPT`, `SIV REJECT`: PSA state of the two vendor slots and the trial flow. Accept only on explicit command; explain what happens if a trial image reboots without it.
- Interrupt masking of flash erases (chip-limits #8) must not lose UART data: no reception is in progress while writing flash.

### 5. Host tools and tests

- `tools/siv_send.py`: pyserial, `--port`, sends a container, then optionally runs verify/install and prints the result lines. `--dry-run` and a fake transport for tests. Never opens a port without `--port`.
- Host tests in the existing firmware host-test project (`tests/fw`, run by `scripts/test-fw-host.ps1` and therefore `check.ps1`): RFC 5297 A.1 and A.2 with the software backend; zero-length, short, block-boundary and long messages; every chunk-split pattern for lengths 0..80; AD count and zero-length AD cases; latch-after-error; container parser bounds (including truncations at every byte of a small container); a fake PSA FWU proving that nothing is written when the first-pass tag fails, and that a second-pass failure cancels and cleans and never finishes or installs.
- A Python test that encrypts with `cryptography` and decrypts with the C core (and the reverse). Skip with a clear message only if `cryptography` cannot be imported.
- `scripts/flash-siv.ps1`: adapted from `flash.ps1` for `build/siv/<version>`, same restrictions, `-DryRun` supported. Only run it with `-DryRun`.

### 6. Docs

- `docs/siv-ota.md`: what it is, algorithm and key layout, container, data flow (short diagram), why verify-before-write uses PSRAM, what a product without PSRAM would need (streaming to the inactive slot, unverified plaintext in flash until the tag is checked, cancel on failure), threat notes (SIV authenticates with a shared symmetric key; the ECDSA signature checked by BL2 remains required; downgrade handling; AD binding), memory and flash numbers, open items (external layout and AD, key provisioning, key storage in the HSM, transport), and a results table with "board pending" cells.
- `docs/tasks/SIV1-board-handoff.md`: exact steps and expected output for the owner, in order: build both versions, **warning that flashing this image replaces the normal one, with a different flash map, and loses the stored pack and saved Wi-Fi settings**, flash v1.0.0.0, `SIV INFO/KAT/BENCH`, load and install v1.1.0.0, reboot, status, accept; then the negative tests (bad tag, wrong AD, truncated, older version, reject/rollback, power loss in the middle of install); then how to restore the normal image.
- `docs/chip-limits.md` / `docs/software-limitations.md` entries for anything new (HSM cannot read external memory, no SIV mode, segmented-call constraints). Don't edit `docs/ROADMAP.md`.

## Acceptance criteria

- [ ] `powershell -ExecutionPolicy Bypass -File scripts/check.ps1` passes, including the new tests
- [ ] `scripts/build-siv.ps1 -Version 1.0.0.0` and `-Version 1.1.0.0` build with 0 warnings in our files; both signed images fit the OTA slot; sizes reported
- [ ] `scripts/flash-siv.ps1 -Version 1.0.0.0 -DryRun` prints the expected command
- [ ] `siv_pack.py` round trip on the real `primary_vendor_image.sign.bin` of v1.1.0.0, decrypted by the C core too
- [ ] No HSM-visible buffer in PSRAM, DTCM choice justified, checked from the map file
- [ ] `firmware/cc35xx/`, `platform/`, `common/`, `ui/`, `assets/`, `config/`, `sim/` unchanged; `git diff --stat` shows only the new files, test/CMake additions and docs
- [ ] No fuse/OTP call reachable (evidence given)

If something in TI's flow blocks this (for example the version setting, or linking FWU without Wi-Fi), finish everything else, keep the build passing, and report the blocker precisely. Do not work around signing, rollback or fuse settings.

## Final message format

1. Files added or changed
2. Design choices and deviations from this spec
3. Fuse/OTP evidence per call (file:line)
4. Numbers: image and slot sizes, RAM and flash use, buffer placement, host test count
5. Commands run with results (checks, builds, dry run, round trip)
6. Board test commands in order, with expected output
7. Risks, things not verified, follow-ups

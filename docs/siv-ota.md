# Standalone AES-SIV OTA trial

The demo runs on board #2X with the IS25WJ032F 4 MiB flash and 8 MiB stacked PSRAM. The M33 application uses FreeRTOS, XDS110 UART, HSM AES-CMAC and AES-CTR, and TI PSA FWU. The normal SPI Screen image has a different flash map. Follow the [board handoff](tasks/SIV1-board-handoff.md) before programming.

## Algorithm and container

RFC 5297 `AEAD_AES_SIV_CMAC_256` uses two AES-128 keys. The first 16 bytes of the 32-byte key compute S2V with CMAC. The second 16 bytes run CTR with bits 31 and 63 cleared in the S2V result, counting from the right. The sealed bytes are `V || C`. The streaming implementation keeps up to 31 final plaintext bytes for `xorend`. It emits unverified plaintext on each update and compares the recomputed tag in constant time at finalization.

The container is little-endian. All lengths count bytes.

| Offset | Contents |
|---:|---|
| 0 | `SIV1` magic, 4 bytes |
| 4 | Header byte count, `u16`, up to 4,096 |
| 6 | Flags, `u16`, zero |
| 8 | Plaintext byte count, `u32` |
| 12 | AD string count, `u32`, up to 125 |
| 16 | One `u32` length per AD string, then those strings in order |
| Header end | 16-byte `V`, then exactly the declared byte count of `C` |

The entire header is AD string zero. The default following strings are `cc35-siv-demo` and the signed image's canonical `major.minor.revision.build`. The parser rejects bounds violations and extra bytes, with a 2 MiB ceiling on the complete container. The file layout and AD interpretation are in `core/siv_container.*` and `tools/siv_pack.py`. The encrypted input is the byte-for-byte Toolbox `primary_vendor_image.sign.bin`.

## Update flow

```mermaid
flowchart LR
    A[UART CRC frames] --> B[Staged ciphertext in PSRAM]
    B --> C[Pass 1, authenticate in DMEM]
    C --> D[Check AD, GPE size and slot]
    D --> E[Pass 2, decrypt and write inactive vendor slot]
    E --> F{Tag valid}
    F -->|Yes| G[Finish and stage for BL2 trial]
    F -->|No| H[Cancel and clean inactive slot]
```

PSRAM allows the first pass to verify the whole container before entering PSA FWU. The app wipes the plaintext staging buffer. It retains the verified manifest for the second pass and checks the second-pass manifest against it. Flash is accessed with UART RX disabled, including DMA, because XMEM erase masks interrupts. `LOAD` uses 1,036-byte frames with magic `SV`, a little-endian `u32` sequence and `u16` length, a 1,024-byte payload field padded with zeros, and a `u32` CRC32 of the first 1,032 bytes. Each data frame is acknowledged. A zero-length frame at the next sequence ends the upload and checks the whole-container CRC. Stop-and-wait keeps the UART idle during install. A partial frame timeout requires a new `LOAD`.

A product without PSRAM could stream into the inactive slot with unverified plaintext in flash until the last tag check. It would need to defer finish/install, cancel and clean on failure, and design its power-loss recovery and threat model around that write-before-authentication window.

The running version and authenticated manifest version gate downgrade and cross-major updates. BL2 still checks the vendor signature during trial. SIV authenticates possession of a symmetric key. The public RFC demo key provides a reproducible test, with no confidentiality or sender authentication against anyone who knows it. In production, the ECDSA boot signature remains required and AD should bind the intended product and version. The demo blocks `ACCEPT` with `reason=otp_policy` while in trial. TI's SDK sends `OTA_COMMIT_AND_PROTECT` to BL2, and TI documents that committing a trial image can burn the vendor rollback fuse. A reset without acceptance returns to the prior image. `REJECT` followed by `REBOOT` exercises that rollback explicitly.

## Hardware and memory

On CC35xx `HSMXXF3_boot` expects the platform to have brought up the HSM firmware when its clocks are enabled. It initializes the mailbox and submits a system-information query. The M33 app links the HSM mailbox/driver libraries and uses the standard TI boot artifacts produced by Toolbox. It does not upload HSM firmware, provision a HUK, or enable secure protected storage. A reported initialization failure prints `SIV HSM FAIL reason=hsm_init`. Null handles print `reason=aesctr_open` or `reason=aescmac_open`. The SDK may wait for a mailbox reply inside initialization. A banner followed by silence needs board/boot chain diagnosis.

The HSM cannot read PSRAM or XIP flash. The app copies data into word-aligned DMEM and uses zero-byte SysConfig input, output, and auxiliary bounce buffers. The HSM wrapper supplies its own 16 KiB input and output arrays for addresses that require copying, including constants in flash and unaligned buffers. Driver objects, task stack, key arrays and I/O all reside in DMEM. The demo chooses DMEM for every hardware-facing buffer, the linker audit verifies placement, and DTCM is unused. Neither app staging nor benchmark PSRAM uses page zero.

The generated OTA flash map assigns the vendor slots at physical `0x1dd000` and `0x2ee000`, each `0x111000` (1,118,208 bytes). PSA maps signed-file offset 20 to slot offset 4,096, giving 1,114,132 bytes of budget. The linker uses the Toolbox size for this layout and the build audit checks it against both physical slots. Chip-limit #4 applies when a vendor-specific store shifts the normal slot. This demo reserves no such store. `build/siv/<version>/memory.json` reports signed size, headroom, linked memory use, and buffer placement.

| Version | Signed image | Slot headroom | Linked flash, including reserved 8 KiB | DMEM | CRAM | DTCM | PSRAM |
|---|---:|---:|---:|---:|---:|---:|---:|
| `1.0.0.0` | 82,492 B | 1,031,640 B | 84,260 B | 140,710 B | 2,264 B | 0 B | 2,113,536 B |
| `1.1.0.0` | 82,492 B | 1,031,640 B | 84,260 B | 140,710 B | 2,264 B | 0 B | 2,113,536 B |

Both maps place the 32,904-byte HSM workspace at `0x280175d4` and the 49,152-byte app and benchmark workspace at `0x28000db0`. PSRAM holds the 2 MiB upload buffer at `0x60001000` and a separate 16 KiB benchmark source at `0x60201000`.

| Result | Offline evidence | Board #2X |
|---|---|---|
| SIV vectors, stream splits, container and PSA failure injection | Host tests | board pending |
| Signed image fit and DMEM/PSRAM placement | Build map and signed-image audit | board pending |
| CMAC, CTR and SIV at 256–16,384 byte chunks from DMEM and PSRAM | 48 bench configurations, 256 KiB each | board pending |
| UART retry, staged verification, install, trial rejection and fault recovery | Fake sender and PSA tests | board pending |

`BENCH` processes sixteen 16-KiB messages per configuration. `busy_ms` is the elapsed FreeRTOS time in the sole runnable polling task, including any interrupt time. PSRAM timings include the CPU copy. `KAT` includes Appendix A.1/A.2, independent AD reference vectors, cross-backend round trips, interleaved operations, tampering, and restart after abort.

Open items are the external file layout and AD contract, production key provisioning, HSM key storage, transport, and TI confirmation of a fuse-safe permanent OTA commit path.

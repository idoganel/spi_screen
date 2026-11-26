# X1 board test results (2026-11-22)

Task: X1 external SPI0 NOR flash, hardware test per `docs/tasks/X1-board-handoff.md`.

## Setup

- Board: LP-EM-CC35X1ET #2X with PSRAM, already running the X1 image (no flashing done).
- Probe: XDS110 serial LS4205DO, console on COM8 (aux port COM9), 115200 baud, via `tools/console.py`.
- Chip: Winbond W25Q12PWSSIM (1.8 V, 16 MiB, SOIC-8) on SPI0.
- Owner confirmed before first boot with the chip: VCC at pin 8 is about 1.8 V, and /WP (pin 3) and /HOLD (pin 7) are pulled to 1.8 V through 10 k.
- No code, git or flash changes were made. Only docs were edited.

## Verdict

Steps 1-6 PASS. Step 7 (Wi-Fi radio load) NOT RUN: this PC has no `secrets/wifi.json`.

## Results by step

### Step 1 Probe: PASS

```
XF INFO present=1 jedec=ef8018 name=W25Q128JW bytes=16777216 limited=0 sfdp=1 sr1=00 sr2=04 sr3=40 hz=20000000 dma_tx=4 dma_rx=5
XF DATA 000000 534644500a0100ff00080117800000ff      (SFDP signature 53464450)
XF STATUS transactions=19 bytes_read=0 bytes_programmed=0 erases=0 jobs=35 retries=0 failed=0 timeouts=0
```

The name prints as W25Q128JW as the handoff predicted (the W25Q12PW-IM shares ID EF8018). The boot-time `XF PROBE present=1 ...` line was not captured: after `SYS RESET` the console printed only `SYS RESET OK`.

### Steps 2-3 Data test, `XF TEST 0 65536`: PASS at every clock

| XF CLK reported | read ms | read kB/s | program ms | program kB/s | erase ms | errors |
|---|---|---|---|---|---|---|
| 1,000,000 | 695 | 94 | 825 | 79 | 18 | 0 |
| 10,000,000 | 105 | 620 | 205 | 318 | 81 | 0 |
| 20,000,000 | 87 | 746 | 192 | 340 | 81 | 0 |
| 40,000,000 | 62 | 1050 | 170 | 383 | 81 | 0 |

`XF CLK` reported exactly the requested clock each time. 40 MHz is the highest allowed value and is clean. `XF STATUS` after the 40 MHz run: `retries=0 failed=0 timeouts=0 guard_waits=0`. `XF READ 0 256` returned identical data at all four clocks (first line `b61b8074652dc0ce...`).

### Step 4 Guards: PASS (with one wording issue)

```
XF ERASE 1 4k           -> XF ERASE error=unsupported
XF READ 16777216 1      -> XF error=range
XF ERASE 1048577 4k     -> XF ERASE error=unsupported
XF ERASE 1048576 4k     -> XF ERASE ok ms=1       (aligned erase works)
```

Both bad requests were refused. The misaligned erase is reported as `unsupported`, not as an alignment error (cosmetic, see Notes).

### Step 5 Read bench: PASS

```
20 MHz: XF BENCH len=1048576 dtcm_kbs=1886 psram_kbs=1487 jobs=4096 retries=0 failed=0 hz=20000000 bounce_us=569388 repeat=4
40 MHz: XF BENCH len=1048576 dtcm_kbs=3396 psram_kbs=2236 jobs=4096 retries=0 failed=0 hz=40000000 bounce_us=612743 repeat=4
```

### Step 6 Separate bus: PASS

Playback alone (40 MHz clock set, `ASSET PLAY v_motion 30`), then `XF BENCH 1048576 8` followed straight by `ASSET PLAY v_motion 30` in one console call. The bench's final line printed during playback.

| | playback alone | with `XF BENCH 1048576 8` |
|---|---|---|
| achieved fps | 30.000 | 30.000 |
| late / errors | 0 / 0 | 0 / 0 |
| spi_wait_us/frame | 12294 | 11122 |
| decode_us avg / max | 9706 / 10570 | 11206 / 13167 |
| idle_pct | 67 | 53 |
| flash dtcm / psram kB/s | - | 3266 / 2334 |

Concurrent bench line: `jobs=8192 retries=0 failed=0 hz=40000000 bounce_us=843642 repeat=8`.
After: `LCD TIMEOUTS count=0`, `LCD DMA STATUS ... unexpected=0 failed=0 canceled=0`, `LCD DMA SLOTS first=0 second=5`, `XF STATUS retries=0 failed=0 timeouts=0 guard_waits=0`.
Reading flash during playback costs about 1.5 ms more decode time per frame and 14 points of idle, with no late frames and no LCD errors.

### Step 7 Radio load: NOT RUN

`secrets/wifi.json` does not exist on this PC. To finish: provide it, then run `python -B tools/wifi.py --port COM8 --credentials secrets/wifi.json join`, then repeat step 6 while `python -B tools/udpblast.py <board IP> 120 1000` runs, and add `WIFI STATS`.

### Open item closed (2026-11-22, run on the X2 test PC): second pattern and erase-to-ff

Board still on the X1 image, XDS110 serial LS4205DO, console COM8, 40 MHz.

| Command | Result |
|---|---|
| `XF TEST 0 65536 2` | `ok len=65536 erase_ms=81 prog_ms=166 prog_kbs=393 read_ms=65 read_kbs=997 errors=0` |
| `XF ERASE 0 64k` | `ok ms=84` |
| `XF READ 0 32` | all `ff` |
| `XF STATUS` | `retries=0 failed=0 timeouts=0 guard_waits=0` |

Log: `build/x2-board/x1-close.log`.

## Notes for the owner (nothing fixed, would be task X1b)

1. Misaligned `XF ERASE` returns `error=unsupported` instead of an alignment error. The refusal is correct, the name is not.
2. After `SYS RESET` on this PC the console showed only `SYS RESET OK`, with no boot banner or `XF PROBE` line, so the banner build string was not re-verified. `XF INFO` confirms the probe data. A power cycle or a longer idle after reset may capture the banner.
3. COM port: at first COM8 was listed but not openable (port-number conflict with a Silicon Labs CP2105 in Windows). After the owner re-mapped it, COM8/COM9 worked.
4. Nothing new for `docs/chip-limits.md` or `docs/software-limitations.md`.

## Docs updated

- `docs/ROADMAP.md`: X1 row marked done on board with key numbers, step 7 noted as not run.
- `docs/firmware.md` § X1: heading updated and a "Board results (2026-11-22)" subsection added.

---

# Appendix: raw console logs


## step0-reset.txt

```

>>> 

>>> SYS RESET
SYS RESET
SYS RESET OK
> 
```

## step1-probe.txt

```

>>> 

>>> XF INFO
XF INFO
XF INFO present=1 jedec=ef8018 name=W25Q128JW bytes=16777216 limited=0 sfdp=1 sr1=00 sr2=04 sr3=40 hz=20000000 dma_tx=4 dma_rx=5
> 
>>> XF SFDP
XF SFDP
XF DATA 000000 534644500a0100ff00080117800000ff
XF DATA 000080 e520f9ffffffff0744eb086b083b42bbfeffffffffff0000ffff44eb0c200f52
XF DATA 0000a0 10d80000162a010186e114c2e96376337a757a75f7a2d55c39f66dffe930f880
XF DATA 0000c0 0000000000002c0000000000f6f4ffff0f000000060d44bd27ed080d
> 
>>> XF STATUS
XF STATUS
XF STATUS transactions=19 bytes_read=0 bytes_programmed=0 erases=0 jobs=35 retries=0 failed=0 timeouts=0 guard_waits=0 guard_max_us=0 bounce_bytes=0 bounce_us=0
> 
```

## step1-boot.txt

```

>>> 

>>> SYS RESET
SYS RESET
SYS RESET OK
> 
```

## step2-3-data.txt

```
##### 1000000

>>> 

>>> XF CLK 1000000
XF CLK 1000000
XF CLK hz=1000000
> 
>>> XF TEST 0 65536
XF TEST 0 65536
XF TEST ok len=65536 erase_ms=18 prog_ms=825 prog_kbs=79 read_ms=695 read_kbs=94 errors=0
> 
>>> XF STATUS
XF STATUS
XF STATUS transactions=2106 bytes_read=65536 bytes_programmed=65536 erases=1 jobs=3951 retries=0 failed=0 timeouts=0 guard_waits=0 guard_max_us=0 bounce_bytes=0 bounce_us=0
> 
>>> XF READ 0 256
XF READ 0 256
XF DATA 000000 b61b8074652dc0ce88bf212719a459f9eecda75d2b0533cf70b461d85f16bcfa
XF DATA 000020 2ae313f66a641acff8aa5b12c703a27d52c4bda781580c23e7ebc597457f0cad
XF DATA 000040 e93887b187d116604ce9d5ec448b1060763887ca66e93a0a54a6a781c35e5e61
XF DATA 000060 81c00993bde738277346cd1af11ba0121547d354907dfa35186a59b0c01f68ad
XF DATA 000080 1a2fea82521ce7f2c059e6a3b37b0109e627f59db95c4f1322937e9731ce8952
XF DATA 0000a0 603c30fd8f9456f7402858ec834e912066724ec6e1a1ab0624fdab4016cdd5b5
XF DATA 0000c0 4a0b091ecd6cb36f365612dbfd8a1c95f47f54102be0ba4a1ce31cb04fe3a5b5
XF DATA 0000e0 a28143fa3de6efdb47517f35bb628811cefe5d73213096948a4dfe6e1b47f0b8
> ##### 10000000

>>> 

>>> XF CLK 10000000
XF CLK 10000000
XF CLK hz=10000000
> 
>>> XF TEST 0 65536
XF TEST 0 65536
XF TEST ok len=65536 erase_ms=81 prog_ms=205 prog_kbs=318 read_ms=105 read_kbs=620 errors=0
> 
>>> XF STATUS
XF STATUS
XF STATUS transactions=4631 bytes_read=131328 bytes_programmed=131072 erases=2 jobs=8743 retries=0 failed=0 timeouts=0 guard_waits=0 guard_max_us=0 bounce_bytes=0 bounce_us=0
> 
>>> XF READ 0 256
XF READ 0 256
XF DATA 000000 b61b8074652dc0ce88bf212719a459f9eecda75d2b0533cf70b461d85f16bcfa
XF DATA 000020 2ae313f66a641acff8aa5b12c703a27d52c4bda781580c23e7ebc597457f0cad
XF DATA 000040 e93887b187d116604ce9d5ec448b1060763887ca66e93a0a54a6a781c35e5e61
XF DATA 000060 81c00993bde738277346cd1af11ba0121547d354907dfa35186a59b0c01f68ad
XF DATA 000080 1a2fea82521ce7f2c059e6a3b37b0109e627f59db95c4f1322937e9731ce8952
XF DATA 0000a0 603c30fd8f9456f7402858ec834e912066724ec6e1a1ab0624fdab4016cdd5b5
XF DATA 0000c0 4a0b091ecd6cb36f365612dbfd8a1c95f47f54102be0ba4a1ce31cb04fe3a5b5
XF DATA 0000e0 a28143fa3de6efdb47517f35bb628811cefe5d73213096948a4dfe6e1b47f0b8
> ##### 20000000

>>> 

>>> XF CLK 20000000
XF CLK 20000000
XF CLK hz=20000000
> 
>>> XF TEST 0 65536
XF TEST 0 65536
XF TEST ok len=65536 erase_ms=81 prog_ms=192 prog_kbs=340 read_ms=87 read_kbs=746 errors=0
> 
>>> XF STATUS
XF STATUS
XF STATUS transactions=7205 bytes_read=197120 bytes_programmed=196608 erases=3 jobs=13633 retries=0 failed=0 timeouts=0 guard_waits=0 guard_max_us=0 bounce_bytes=0 bounce_us=0
> 
>>> XF READ 0 256
XF READ 0 256
XF DATA 000000 b61b8074652dc0ce88bf212719a459f9eecda75d2b0533cf70b461d85f16bcfa
XF DATA 000020 2ae313f66a641acff8aa5b12c703a27d52c4bda781580c23e7ebc597457f0cad
XF DATA 000040 e93887b187d116604ce9d5ec448b1060763887ca66e93a0a54a6a781c35e5e61
XF DATA 000060 81c00993bde738277346cd1af11ba0121547d354907dfa35186a59b0c01f68ad
XF DATA 000080 1a2fea82521ce7f2c059e6a3b37b0109e627f59db95c4f1322937e9731ce8952
XF DATA 0000a0 603c30fd8f9456f7402858ec834e912066724ec6e1a1ab0624fdab4016cdd5b5
XF DATA 0000c0 4a0b091ecd6cb36f365612dbfd8a1c95f47f54102be0ba4a1ce31cb04fe3a5b5
XF DATA 0000e0 a28143fa3de6efdb47517f35bb628811cefe5d73213096948a4dfe6e1b47f0b8
> ##### 40000000

>>> 

>>> XF CLK 40000000
XF CLK 40000000
XF CLK hz=40000000
> 
>>> XF TEST 0 65536
XF TEST 0 65536
XF TEST ok len=65536 erase_ms=81 prog_ms=170 prog_kbs=383 read_ms=62 read_kbs=1050 errors=0
> 
>>> XF STATUS
XF STATUS
XF STATUS transactions=9758 bytes_read=262912 bytes_programmed=262144 erases=4 jobs=18481 retries=0 failed=0 timeouts=0 guard_waits=0 guard_max_us=0 bounce_bytes=0 bounce_us=0
> 
>>> XF READ 0 256
XF READ 0 256
XF DATA 000000 b61b8074652dc0ce88bf212719a459f9eecda75d2b0533cf70b461d85f16bcfa
XF DATA 000020 2ae313f66a641acff8aa5b12c703a27d52c4bda781580c23e7ebc597457f0cad
XF DATA 000040 e93887b187d116604ce9d5ec448b1060763887ca66e93a0a54a6a781c35e5e61
XF DATA 000060 81c00993bde738277346cd1af11ba0121547d354907dfa35186a59b0c01f68ad
XF DATA 000080 1a2fea82521ce7f2c059e6a3b37b0109e627f59db95c4f1322937e9731ce8952
XF DATA 0000a0 603c30fd8f9456f7402858ec834e912066724ec6e1a1ab0624fdab4016cdd5b5
XF DATA 0000c0 4a0b091ecd6cb36f365612dbfd8a1c95f47f54102be0ba4a1ce31cb04fe3a5b5
XF DATA 0000e0 a28143fa3de6efdb47517f35bb628811cefe5d73213096948a4dfe6e1b47f0b8
> 
```

## step4-guards.txt

```

>>> 

>>> XF ERASE 1 4k
XF ERASE 1 4k
XF ERASE error=unsupported
> 
>>> XF READ 16777216 1
XF READ 16777216 1
XF error=range
> 
```

## step4b-erase-aligned.txt

```

>>> 

>>> XF ERASE 1048576 4k
XF ERASE 1048576 4k
XF ERASE ok ms=1
> 
>>> XF ERASE 1048577 4k
XF ERASE 1048577 4k
XF ERASE error=unsupported
> 
```

## step5-bench.txt

```
##### 20000000

>>> 

>>> XF CLK 20000000
XF CLK 20000000
XF CLK hz=20000000
> 
>>> XF BENCH 1048576 4
XF BENCH 1048576 4
XF BENCH start len=1048576 repeat=4
> XF BENCH len=1048576 dtcm_kbs=1886 psram_kbs=1487 jobs=4096 retries=0 failed=0 hz=20000000 bounce_us=569388 repeat=4

>>> XF STATUS
XF STATUS
XF STATUS transactions=11828 bytes_read=8651776 bytes_programmed=262144 erases=4 jobs=22621 retries=0 failed=0 timeouts=0 guard_waits=0 guard_max_us=0 bounce_bytes=4194304 bounce_us=569388
> ##### 40000000

>>> 

>>> XF CLK 40000000
XF CLK 40000000
XF CLK hz=40000000
> 
>>> XF BENCH 1048576 4
XF BENCH 1048576 4
XF BENCH start len=1048576 repeat=4
> XF BENCH len=1048576 dtcm_kbs=3396 psram_kbs=2236 jobs=4096 retries=0 failed=0 hz=40000000 bounce_us=612743 repeat=4

>>> XF STATUS
XF STATUS
XF STATUS transactions=13888 bytes_read=17040384 bytes_programmed=262144 erases=4 jobs=26741 retries=0 failed=0 timeouts=0 guard_waits=0 guard_max_us=0 bounce_bytes=8388608 bounce_us=1182131
> 
```

## step6a-playback-alone.txt

```

>>> 

>>> XF CLK 40000000
XF CLK 40000000
XF CLK hz=40000000
> 
>>> ASSET PLAY v_motion 30
ASSET PLAY v_motion 30
LV OK

>>> LCD DMA STATUS
ASSET PLAY v_motion src=store frames=180 target_fps=30/1 achieved_fps=30.000 late=0 decode_us_avg=9706 decode_us_max=10570 spi_wait_us/frame=12294 decoded_bytes/frame=100800 sent_bytes/frame=100800 compressed_bytes/frame=9086 elapsed_us=6000000 errors=0 windows_cmd=87935 windows_continued=973 idle_pct=67
LV OK
ASSET OK
> LCD DMA STATUS
LCD DMA STATUS path=txonly jobs=88908 completed=88908 unexpected=0 unexpected_bits=00000000 idle_wait_max_us=731 cancels=0 sdk_completed=0 failed=0 canceled=0 csn_deassert=0 other=0 short=0
LCD DMA SLOTS first=0 second=5
> 
>>> LCD TIMEOUTS
LCD TIMEOUTS
LCD TIMEOUTS count=0 recovered=0 latched=0 consecutive=0 bits=0 order=0 staged=0 bytes=0 hz=0 window=0,0,0,0 elapsed_us=0 timeout_ms=0
> 
```

## step6b-concurrent.txt

```

>>> 

>>> XF CLK 40000000
XF CLK 40000000
XF CLK hz=40000000
> 
>>> XF BENCH 1048576 8
XF BENCH 1048576 8
XF BENCH start len=1048576 repeat=8
> 
>>> ASSET PLAY v_motion 30
ASSET PLAY v_motion 30
LV OK
XF BENCH len=1048576 dtcm_kbs=3266 psram_kbs=2334 jobs=8192 retries=0 failed=0 hz=40000000 bounce_us=843642 repeat=8
ASSET PLAY v_motion src=store frames=180 target_fps=30/1 achieved_fps=30.000 late=0 decode_us_avg=11206 decode_us_max=13167 spi_wait_us/frame=11122 decoded_bytes/frame=100800 sent_bytes/frame=100800 compressed_bytes/frame=9086 elapsed_us=6000000 errors=0 windows_cmd=93816 windows_continued=1940 idle_pct=53
LV OK
ASSET OK
> 
>>> 

>>> LCD DMA STATUS
LCD DMA STATUS
LCD DMA STATUS path=txonly jobs=97077 completed=97077 unexpected=0 unexpected_bits=00000000 idle_wait_max_us=731 cancels=0 sdk_completed=0 failed=0 canceled=0 csn_deassert=0 other=0 short=0
LCD DMA SLOTS first=0 second=5
> 
>>> LCD TIMEOUTS
LCD TIMEOUTS
LCD TIMEOUTS count=0 recovered=0 latched=0 consecutive=0 bits=0 order=0 staged=0 bytes=0 hz=0 window=0,0,0,0 elapsed_us=0 timeout_ms=0
> 
>>> XF STATUS
XF STATUS
XF STATUS transactions=18014 bytes_read=33817600 bytes_programmed=262144 erases=5 jobs=34991 retries=0 failed=0 timeouts=0 guard_waits=0 guard_max_us=0 bounce_bytes=16777216 bounce_us=2025773
> 
```

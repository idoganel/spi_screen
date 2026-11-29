# FE1. Audio during sector erase

## Findings from SDK 10.20.00.39

1. `HwiP_disable()` uses **BASEPRI**, both from task context and from an ISR.
   The linked `ulSetInterruptMask` writes `0x10`. SysConfig sets
   `configPRIO_BITS=4` and `configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY=1`,
   so priority 0 can run and priorities 1–15 wait. A priority-0 handler must
   stay outside FreeRTOS, including its FromISR APIs. The generated I2S
   priority is `~0`, which HwiP maps to priority 14. The task-context restore
   drops BASEPRI at the outermost critical exit, letting pending IRQs and a
   resulting PendSV run.
   See SDK `kernel/freertos/dpl/HwiPWFF3_freertos.c:91–112,185–205,313–322`,
   `source/third_party/freertos/portable/GCC/ARM_CM33_NTZ/non_secure/portasm.c:202–230`,
   `source/third_party/freertos/portable/ARMv8M/non_secure/port.c:787–809`,
   and generated `build/fw/syscfg/FreeRTOSConfig.h:198,212,228` and
   `build/fw/syscfg/ti_drivers_config.c:222`.
2. Startup sets VTOR to the flash reset vectors. The first driverlib
   `IntRegister` copies them to the RAM table and moves VTOR. At playback the
   stock I2S slot points to `HwiP_dispatch`, which loads an object from its
   dispatch table, invokes the SDK ISR, then yields. The SDK ISR checks
   flags, dispatches its pointer-update function, walks the transaction list,
   programs NEXT and invokes the project completion or error callback.
   The callbacks read DMEM transaction/audio state and call List, metrics,
   FreeRTOS tick and notification functions. The stock dispatch, SDK I2S
   handler, callbacks, and RTOS calls link to XIP flash. The stock map also
   places the `I2S_config` handle in XIP flash, the HwiP dispatch table in
   DTCM, and the mutable I2SWFF3 object in DMEM. The existing RAM vector
   table alone cannot make that path available during STIG.
   See SDK `kernel/freertos/startup/startup_cc35xx_ticlang.c:58,111`,
   `source/ti/devices/cc35xx/driverlib/interrupt.c:95,119–134`,
   `kernel/freertos/dpl/HwiPWFF3_freertos.c:106–111,218–226`,
   `source/ti/drivers/i2s/I2SWFF3.c:383–473,496–587`,
   [linker placements](../firmware/cc35xx/cc35xx_freertos.cmd), and
   [project callbacks](../platform/cc35xx/audio_i2s.c).
3. Private I2S DMA preloads a current and a next PCM buffer. DMA moves NEXT
   into current at a boundary, clears NEXT and signals DMA_OUT. Software
   must write NEXT again before current runs out. The 8-bit end-frame index
   permits 256 frames per DMA block. The SDK divides larger fixed
   transactions into hardware blocks. Two full 256-frame blocks provide
   at most 23.22 ms at 22.05 kHz or 11.61 ms at 44.1 kHz. In steady state
   an erase can start just before a re-arm is due, leaving about one block.
   See SDK `source/ti/drivers/i2s/I2SWFF3.c:310–319,581–585,687–713,1151–1161`,
   `source/ti/devices/cc35xx/driverlib/i2s.h:383–393`,
   `source/ti/devices/cc35xx/inc/hw_i2s.h:190–204,458–465`,
   and SWRU626 §22.5.5.2.
4. I2S has its own pointer DMA. The 16-bit DTCM failure in doom chip-limits
   #3 was measured with SPI host DMA. The available I2S evidence does not
   establish 16-bit DTCM behavior. All FE1 PCM stays in the board-proven
   DMEM range. See [audio DMA and timing](audio.md#i2s-and-scheduling) and
   the SDK's `AIFOPTNXT` description cited above.

## Builds

- **0** retains the O1b2 pause/resume around slot start and cleanup. The
  FR1 command still deliberately overlaps DMA playback with flash IO so it
  acts as the raw hardware control.
- **1** keeps the four software transactions and defaults to 512 frames
  per transaction. `CC35_AUDIO_FRAMES` accepts 256, 512, 1024, or 2048
  in this mode. Slot erase leaves audio active. The SDK retains BASEPRI
  across each sector, and the sector-restored hook gives the high-priority
  audio task a chance to refill before the next sector. Larger transactions
  cannot meet the typical blackout on this I2S peripheral. Expect gaps in
  this control and use the result to separate software depth from IRQ service.
- **2** keeps 256-frame DMA blocks. A dedicated CRAM leaf replaces only
  the I2S runtime vector, while I2SWFF3 still opens, primes, clocks, and
  stops the peripheral. XMEM keeps its own mutex, range checks, and
  BASEPRI critical section. The sector wrapper temporarily raises the
  RAM I2S vector to priority 0 after confirming the expected mask, vector,
  and priority isolation. The IRQ only re-arms predecoded DMEM PCM, records
  completions, and sets fault/measurement fields. It stays at the stock
  priority outside the erase and the audio task handles decode and recovery.

`CC35_ERASE_AUDIO_MS=60` sizes the reserve at the highest playback rate.
The ring holds 14 × 256 stereo PCM16 frames in 14,336 B of DMEM. Eleven blocks
cover 63.85 ms at 44.1 kHz, with three additional blocks for DMA ownership,
playback phase, and one completion before refill. This covers the prior 47.6 ms A/V maximum and the 59.6 ms
joined-idle maximum, both erase API upper bounds. Measure the 16 MB part
independently. The linker and disassembly audit
checks the ISR, CRAM vectors, linked literal references, exception stacks,
and PCM/metadata placement. The wrapper leaves the priority at its stock
value and reports a skipped window if runtime isolation checks fail.

The default slot-erase behavior is selected in
[ota_verify.c](../platform/cc35xx/ota/ota_verify.c). Verified OTA input reaches
`siv_fwu_start` through [the streaming verifier](../common/ota/siv_ota.c).
The pause spans preparation and `psa_fwu_start`, and also applies to explicit
cleanup. See [the FWU adapter](../firmware/siv_demo/app/siv_fwu.c).

Before and after FE1, the default image had identical contents and layout
for all ten loadable ELF segments (1,734,088 file bytes in total). The
signed vendor image differed only within the Toolbox's final 72-byte
signature field.

## Board #2X result, 2026-11-29

The 4 MB IS25WJ032F ran with Wi-Fi off. Each row started a 22.05 kHz
`AUDIO TONE 1000 60000` and ran `FLASH STRESS 4 32 0 4096`. The logs are
in `build/bench/fe1/`. All four runs completed 128 erases in about 14 s.

| Mode | Erase p50 / p99 / max (µs) | Final audio status |
| --- | --- | --- |
| 0 | 25,999 / 30,999 / 32,012 | 4 underruns, 3 recoveries, 0 errors, stopped at frame 96,000 |
| 1 | 25,999 / 30,188 / 30,188 | 4 underruns, 3 recoveries, 0 errors, stopped at frame 94,208 |
| 2 | 25,999 / 29,999 / 30,408 | 4 underruns, 3 recoveries, 4 errors, stopped at frame 94,208. `erase_irq_windows=0 erase_irq_services=0 erase_irq_skipped=4` |
| 0 | 25,999 / 31,300 / 31,300 | 4 underruns, 3 recoveries, 0 errors, stopped at frame 96,000 |

All four tones latched `failed_recoveries=3 failed=1` near 4.3 s of
confirmed playback. Mode 2 refused priority promotion on all four erases it
attempted while audio was healthy. The old image recorded only the refusal
count, so the runtime condition cannot be recovered from those logs.

The strongest remaining candidate is an enabled external IRQ at priority 0.
The runtime priority grouping is another candidate because early boot can
configure AIRCR before the app starts. Offline checks narrowed the diagnosis:

- A local FE1 mode-2 reproduction places the SDK's 512-byte-aligned
  `.ramVecs` at `0x00003a00`, inside the non-secure CRAM range
  `0x00000000..0x00007fff` in SWRU626 Table 4-1 and the
  [linker script](../firmware/cc35xx/cc35xx_freertos.cmd).
- SDK `XMEMWFF3.c:1321–1331` calls the wrapper under `HwiP_disable`.
  `HwiPWFF3_freertos.c:185–205` invokes the FreeRTOS task critical section.
  The linked `ulSetInterruptMask` writes BASEPRI `0x10`, and
  `ClockPWFF3_freertos.c:745–748` and `FlashWFF3.c:505–508` leave it
  alone. The baseline disassembly reads PRIMASK before masking.
- SDK `I2SWFF3.c:140–150` sets up the normal I2S interrupt on open.
  The project registers the CRAM leaf immediately afterward using
  `IntRegister` (`interrupt.c:107–134`). Mode 2's advancing position
  before the stress run confirms the leaf was servicing playback then.
  SDK `HwiPWFF3_freertos.c:91–116` sets the I2S priority to 14 from the
  generated default, and FreeRTOS `port.c:1070–1074` sets PendSV and
  SysTick to 15. These are configuration and code findings. The refusal
  requires a snapshot at the erase call to identify the actual register.

## FE1b status

The mode-2 wrapper reads the vector only if the whole hardware table is
in CRAM and aligned. It checks the exact Thumb entry and all the mask and
priority conditions before promotion. It now holds PRIMASK until XIP returns
when there is no promotion. The old fallback restored PRIMASK before the
erase, which could have let an unexpected priority-0 handler run from flash.
The [SDK workaround log](software-limitations.md#fe1-xmem-sector-hook-and-direct-ram-i2s-vector)
tracks the boundary.

Mode 2 appends the same fields to `FLASH STRESS STATUS`, `FLASH STRESS DONE`
and the `AUDIO STATUS` diagnostics. `erase_irq_skipped` counts refused
promotions while the I2S leaf is active and healthy. Idle and recovery
windows do not attempt promotion. `erase_skip_mask` ORs all refusals since
boot or the start of the most recent stress run.

| Bit | Failed check | Recorded value |
| --- | --- | --- |
| `0x001` | PRIMASK already set | |
| `0x002` | BASEPRI differs from `0x10` | `erase_skip_basepri` |
| `0x004` | PRIGROUP splits implemented priority bits | `erase_skip_prigroup` |
| `0x008` | VTOR outside CRAM or misaligned | `erase_skip_vtor` |
| `0x010` | I2S vector entry differs from the CRAM leaf | `erase_skip_i2s_vector` |
| `0x020` | I2S disabled in the NVIC | |
| `0x040` | I2S priority already 0 | |
| `0x080` | PendSV priority 0 | |
| `0x100` | SysTick priority 0 | |
| `0x200` | Another enabled external IRQ at priority 0 | `erase_skip_irq` (NVIC IRQ number, vector index minus 16) |
| `0x400` | DebugMonitor enabled at priority 0 | |

Each value records the most recent failure of its check. Interpret the value
only when the corresponding bit is set. `erase_skip_irq=-1` means no other
priority-0 IRQ was recorded.

With `CC35_FLASH_RADIO_TEST=1`, a console tone keeps retrying after three
failed recoveries, using the existing backoff and bounded drain. Its usual
duration and `AUDIO STOP` still end it. `FLASH STRESS` reports run deltas
for underruns and `audio_silent_ms`, the measured RTC time with I2S clocks
stopped for recovery, rounded down to milliseconds. `AUDIO STATUS` reports
the current playback's corresponding `silent_ms`. This is a lower bound
on audible gaps because DMA can starve before clocks stop or after clocks
restart. `audio_erase_no_gap` counts successful sector calls with live
DMA at both boundaries in the same session and no intervening underrun or
recovery silence. An audio capture is needed to measure sample-level gaps.

Mode-2 linker usage on 4 MB with `CC35_XFLASH=0`, in bytes:

| Region | FE1 | FE1b |
| --- | ---: | ---: |
| Flash | 1,722,220 | 1,723,124 |
| CRAM | 14,660 | 14,660 |
| DTCM | 63,129 | 63,193 |
| DMEM | 482,725 | 482,821 |

## FE1c RTC isolation

The next 4 MB mode-2 test ran 128 erases with Wi-Fi off and measured a
26.0 ms median and 31.1 ms maximum. It recorded `erase_irq_windows=0`,
`erase_irq_skipped=44`, `erase_skip_mask=0x200` and `erase_skip_irq=49`.
The tone retried through 44 underruns with `audio_silent_ms=4774`.

1. `Power_init` enables RTC channel 0 events and IRQ 49 for sleep wakeup.
   `HwiP_enableInterrupt` only calls `IntEnable`, leaving the default
   priority 0 in place. The sleep policy arms the compare before sleep,
   then disarms it and clears both the peripheral event and NVIC pending
   bit before restoring PRIMASK. ClockP uses SysTimer channel 1 separately.
   See SDK `PowerWFF3.c:199–230`, `HwiPWFF3_freertos.c:230–235`,
   `driverlib/interrupt.c:211–229`, `PowerWFF3_freertos.c:143–144,367–396,547`,
   and `ClockPWFF3_freertos.c:150–171`.
2. Exception 65 starts at the generated default `Exception_handlerSpin`
   entry (`build/fw/syscfg/ti_freertos_config.c:230–231`). The SDK copies
   the vectors into CRAM on first registration (`driverlib/interrupt.c:119–134`).
   The 4 MB mode-2 map puts `.ramVecs` at `0x00003a00` and
   `Exception_handlerSpin` at XIP address `0x14113f10` with Thumb entry
   `0x14113f11`. The linked handler disables interrupts and loops without
   calling anything (`ExceptionArmV8M.c:72–77`). The sleep policy consumes
   the normal event with PRIMASK set. The board's skip record only shows
   that IRQ 49 was enabled during erase.
3. XIP fetches can fault. The SDK uses CRAM for its STIG path and even
   checks for XIP readiness after restoring OTFDE. See the TRM register
   and SDK references in [chip limits](chip-limits.md#16-xip-instruction-fetches-can-fault-during-the-sdks-stig-erase-window).

Mode 2 moves the enabled RTC IRQ from priority 0 to 1 under PRIMASK before
the isolation scan. The scan still examines every enabled external IRQ
other than I2S. Promotion requires the original runtime checks, including
BASEPRI `0x10`, which masks the new RTC priority. The wrapper restores both
priorities under PRIMASK after each sector and preserves RTC pending state.
Any pending RTC event is deferred by at most that sector window, about
32 ms measured on board #2X. In normal operation Power arms the compare
in idle, outside the running erase task.

The FE1c mode-2 link uses 1,723,156 B of flash (+32 B from FE1b),
14,660 B of CRAM, 63,193 B of DTCM and 482,821 B of DMEM. The RAM use
matches FE1b and includes the same 14,336 B PCM reserve.

## Reviewer board run

The read/write stress test invalidates the stored pack and writes its test
pattern inside the asset store. Back up any installed pack before the run.
Use the correct image for the physical flash and require a successful signed
build/audit before programming. All rows below use `CC35_XFLASH=0` to free
memory for the experiment and keep the same feature set for comparison.

For FE1c on the 4 MB IS25WJ032F, run one row at a time in the order `0`,
`2`, then `0` again for the return control. Keep Wi-Fi off to match FE1.

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables "CC35_FLASH_RADIO_TEST=1 CC35_ERASE_AUDIO=$mode CC35_XFLASH=0"
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1
```

For the 16 MB W25Q12PW, use the same order with the 16 MB layout.

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables "CC35_FLASH_RADIO_TEST=1 CC35_ERASE_AUDIO=$mode CC35_XFLASH=0 CC35_FLASH_MB=16 VERSION=0.3.0.0"
powershell -ExecutionPolicy Bypass -File scripts/flash-16mb.ps1 -Version 0.3.0.0
```

For each row check the boot flash name and `CC35_ERASE_AUDIO`. On board #2X
use the app console at the build's default 4,000,000 baud, 8N1. Establish
the same radio state before playback in every row. If joined, issue
`WIFI JOIN <ssid> <password>` and wait for `WIFI UP` before continuing.
At the console, send these commands in order. Wait for `FLASH STRESS DONE`
before collecting the final status.

```text
SYS RESET
AUDIO TONE 1000 60000
AUDIO STATUS
FLASH STRESS 4 32 0 4096
FLASH STRESS STATUS
AUDIO STATUS
ASSET STORE
SYS MEM
AUDIO STOP
```

Expect `FLASH STRESS start ... store=invalidated reason=none`, then
`completed=128 erase_count=128 verify_errors=0 xmem_errors=0` and
`ASSET STORE absent reason=stress_invalidated`. The first `AUDIO STATUS`
should show `rate=22050 running=1`. The bounded regions are
`0x0db000..0x21b000` on 4 MB and `0x1b3000..0x2f3000` on 16 MB
(end exclusive). Capture `erase_p50_us`, `erase_p99_us`, `erase_max_us`,
`audio_underruns`, `audio_silent_ms`, `audio_erase_no_gap`, `min_ring` and
`audio_errors`. The percentiles use
nearest rank with 1 ms bucket ceilings, using the observed max for the
128 ms and above bucket. Erase API times include scheduling, including
the post-erase refill. `min_ring` is the minimum of the current playback
session, so start a fresh tone before each row.

For 0 and 1, listen for gaps and verify the tone keeps retrying through the
run with `failed=0`. For 2, the success signature is continuous tone, zero
underrun, recovery and I2S-error deltas, `audio_silent_ms=0`, `min_ring>=2`,
`audio_erase_no_gap=erase_irq_windows=erase_count=128`,
`erase_irq_services>0`, and `erase_irq_skipped=0 erase_skip_mask=0x000`.
If promotion still fails, capture both status lines with the mask and
register values before repeating the run. `erase_irq_max_gap_us` covers service intervals
within a sector window, including the start and end tails. At 22.05 kHz
the ordinary service interval is about 11.61 ms. Run an A/V clip at
44.1 kHz separately to exercise the tighter deadline and source decode.

The stress result isolates sector behavior. On the 16 MB board, exercise
the actual OTA install separately with known-good newer signed images
following [the 16 MB OTA procedure](siv-ota.md). The stock install should
pause play during the erase. Variants 1 and 2 should keep the playback
session active through the same phase. Reserve depletion, a peripheral
access stall during STIG, or a late refill can still interrupt output.
Full-subsystem behavior and both flash parts require board confirmation.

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

## Reviewer board run

The read/write stress test invalidates the stored pack and writes its test
pattern inside the asset store. Back up any installed pack before the run.
Use the correct image for the physical flash and require a successful signed
build/audit before programming. All rows below use `CC35_XFLASH=0` to free
memory for the experiment and keep the same feature set for comparison.

For the 4 MB IS25WJ032F, run one row at a time with `$mode` set to
`0`, `1`, `2`, then `0` again for the return control.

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
`audio_underruns`, `min_ring` and `audio_errors`. The percentiles use
nearest rank with 1 ms bucket ceilings, using the observed max for the
128 ms and above bucket. Erase API times include scheduling, including
the post-erase refill. `min_ring` is the minimum of the current playback
session, so start a fresh tone before each row.

For 0 and 1, listen for gaps and check underruns even if audible playback
recovers. For 2, the success signature is continuous tone, zero underrun,
recovery and I2S-error deltas, `min_ring>=2`,
`erase_irq_windows=erase_count`, `erase_irq_services>0`, and
`erase_irq_skipped=0`. `erase_irq_max_gap_us` covers service intervals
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

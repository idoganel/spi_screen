# F3 implementation and review evidence

Baseline: `202c0ee`. Only this worktree was edited. No git writes, hardware,
network, secret-file access or reference-tree edits were used. This report
describes F3; it makes no claims about the parallel A2 implementation.

## Files and integration

| Files | Change |
|---|---|
| `platform/cc35xx/input.{c,h}` | Independent polling task, source normalization, serialized injection and state/stack reporting |
| `platform/cc35xx/input_core.{c,h}` | Portable debounce/hold state machine, SPSC ring, QDEC unwrap and command parser |
| `platform/cc35xx/input_lvgl.{c,h}` | Encoder indev adapter and synchronous command-state response, only called in LVGL task |
| `platform/cc35xx/encoder.{c,h}` | Adapted reference GPT1 QDEC register driver; disabled unless opted in |
| `ui/ui_ctrl.{c,h}` | LVGL-free setpoint clamping, mode cycling and focus order |
| `ui/ui_fan.{c,h}` | Model rendering, group, direct edits, keyboard forwarding and cheap focus styling |
| `ui/ui_demo.{c,h}` | Off profile, held setpoints and continuous speed-dependent icon rotation |
| `platform/cc35xx/lvport.c` | Input startup/console dispatch, off reporting, restore setpoints after benchmark |
| `platform/cc35xx/lvport_model.{c,h}` | New input operation and `LV DEMO off` parsing |
| `firmware/cc35xx/spi_screen.syscfg` | GPIO2/36 pull-down inputs, GPIO17 push pull-up |
| `firmware/cc35xx/makefile` | Validated `CC35_ENCODER=0|1` build switch, default 0 |
| `sim/sim_main.c` | Keyboard group routing, input scripts, state printing and off option |
| `CMakeLists.txt` | New model/core sources and three input tests; Win32 C11 atomic option |
| `tests/test_input.c` | Model limits/cycling, queue full/FIFO/wrap/drop, debounce/hold/wrap, encoder unwrap and parsing |
| `tests/test_ui_input.c` | Actual target indev adapter with mock sources, group keys/focus, idle damage and scene lifecycle |
| `tests/test-input.ps1` | Scripted state, repeat/byte-order image identity and invalid scripts |
| `tests/test_ui_demo.c` | Off rotation/stopped behavior alongside existing demo checks |
| `tests/fw/test_lvport.c` | Off command validation |
| `scripts/bench-f3.ps1` | Rebuild reference sources read-only from git; alternate before/after host captures |
| `docs/firmware.md`, `docs/hardware.md` | Commands, electrical/wiring details and complete board procedure |
| `docs/F3-shared.patch`, this report | Exact shared-file edits and integration/measurement evidence |

[F3-shared.patch](F3-shared.patch) records **every exact added/replaced line**
in the A2-overlap files and related target integration files, with zero-context
hunk line numbers relative to the baseline. The overlap is additive except
for source-list/group wiring and replacing the old two-way demo-name ternary.
`config/lv_conf.h`, `lcd_console.c`, vendored LVGL and ROADMAP were not edited.
The firmware source glob already picks up the new modules.

## Design

The input task is the only producer of a 16-entry, allocation-free SPSC ring;
the LVGL indev callback is the only consumer. Load/store release/acquire
ordering publishes complete events. The target asserts lock-free unsigned
atomics at compile time. MSVC's experimental C11 implementation is used for
host functional tests; its lock-free macro is not used to claim target behavior.
Console request/reply mailboxes serialize injections through the same producer.
Full queues drop the newest event and count it; console reports failed enqueue.

GPIO2/36 are active-high with pull-downs. Polling is independent of rendering:
5 ms interval, 25 ms stable debounce, short-release step, one click after
600 ms stable hold. EC11 is opt-in: GPT1 on GPIO10/11, four counts per detent,
GPIO17 active-low push. Missing wiring is handled by the default-off build
and pull-ups, without an unreliable electrical-presence heuristic.

The group is arc -> mode -> heat. Events edit directly; clicks advance focus,
with no navigate/edit toggle for the user. The target encoder callback consumes
events and applies this explicit policy, then returns a neutral LVGL sample
to prevent the built-in policy from applying them twice. The simulator's
existing bubbling keyboard handler forwards arrows/Enter to the same UI policy.
No key/delete/focus event handlers were added to widgets in the measured
headless scene: focus styling is applied on interaction, keeping draw-event
dispatch costs unchanged. Only small labels/heat segments change styling.

`ui_ctrl` holds speed/mode/heat/focus and pure rules. `ui_fan` owns the active
model and provides read/restore access. Demo is a separate time-based producer
of displayed setpoints. Any input stops it at the current values. In off mode
only icon phase advances, using integer fractional-degree accumulation at
the setpoint speed. Bench restores manual values/focus when it restores the
saved demo mode. Temperature remains a demo value, not a sensor measurement.

## Measurements

MSVC 19.51, Win32 Debug, normal `LV_PROF=0`, RGB565_SWAPPED, 34-row double
buffers, overlay hidden; 4000 requested frames per run, 16 ms simulated steps.
This is host render/capture wall time, not M33 performance. The initial
one-off baseline was 89.38 us. Final paired samples rebuild original UI/demo/
sim sources from `202c0ee` and share the same current LVGL/asset libraries,
with matching `/Od /Ob0 /RTC1 /MDd` compile settings:

| Pair | Before us/frame | After us/frame |
|---|---:|---:|
| 1 | 90.69 | 92.21 |
| 2 | 92.09 | 92.34 |
| 3 | 94.35 | 93.57 |
| Median | **92.09** | **92.34** |

The median difference is **+0.25 us / +0.27%**, smaller than the run-to-run
spread; there is no measurable render regression in these samples. Every
run has exactly **4000 bands, 13,431,776 B total, 3357.944 B/frame**. This
supports unchanged drawing work; it does not establish a board speedup.
Raw samples: `build/f3/host-metrics.json`. Reproduce after check.ps1 with:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/bench-f3.ps1 -ReferenceRevision 202c0ee
```

An attempted copy of the baseline executable was denied by Windows; it was
not retried. The paired comparison compiles the original sources in this
worktree instead. All compiler scratch files remain under `build/f3/reference`.

The idle test checks every flush rectangle after settling: at 50% speed all
damage stays inside x=100..139, y=12..51. At 0%, 100 further 16 ms steps produce
**zero flushes**. Mode/heat focus BMPs under `build/f3/focus-{mode,heat}.bmp`
were inspected visually. Atlas/layout/draw buffers are unchanged.

Final default target build (`CC35_ENCODER=0`, `LV_PROF=0`), from the two
audited memory.json snapshots in `build/f3/{before,after}-memory.json`:

| Region/artifact | Before B | After B | Delta B |
|---|---:|---:|---:|
| Signed application | 445,320 | 461,768 | +16,448 |
| Linker FLASH | 438,620 | 455,068 | +16,448 |
| DTCM | 53,828 | 54,264 | +436 |
| DMEM | 154,896 | 156,944 | +2,048 |
| CRAM | 14,072 | 14,072 | 0 |
| PSRAM | 0 | 0 | 0 |

Static RAM rises **2,484 B**, including the new 2 KiB input stack in DMEM.
The existing 64 KiB LVGL pool, 12 KiB LVGL stack, 16 KiB RTOS heap and both
draw-buffer pairs are unchanged. Group/focus allocations use the existing
LVGL pool; runtime high-water still needs board measurement. Final free
DTCM is 11,271 B, DMEM 363,840 B, CRAM 18,696 B. The signed image leaves
**2,655,288 B** in the 3,117,056 B physical app slot. The final build signs
successfully with **0 project and 0 SDK/generated warnings** and passes the
F2 memory/DMA/slot audit. The image left in `build/fw/toolbox` is the default
button/console build; EC11 remains disabled.

## Validation and board review

The clean host check runs 11 simulator/common tests plus 4 firmware-helper
tests with project `/W4 /WX`. New coverage includes the real target LVGL
adapter with mock input sources, synchronous injection/query state, key/focus
behavior, restoration, repeated fan/full recreation, and idle dirty bounds.
Scripted output is exactly
`STATE speed=10 mode=3 heat=2 focus=speed demo=off`; all four repeat/format
BMP hashes match. Invalid scripts fail with exit 2. Existing A1 asset tests
remain part of the passing suite.

An EC11-enabled clean build also signed and passed the F2 audit with zero
project/SDK warnings. The final image uses default `CC35_ENCODER=0`.
Both use SDK example signing and the same F2 placement/slot constraints.

The exact COM17 sequence, expected STATE/counters, settled 3200 B/frame idle
behavior, zero-speed/no-redraw check, buttons and optional EC11 steps are in
[firmware.md, F3 board review](firmware.md#f3-board-review-implementation-used-no-hardware).
Open COM17 at 115200 baud, 8N1, no flow control only during that reviewer test.
Mode normalization queries the current value because the boot sweep may
already have advanced it; a large negative turn clamps speed/heat but wraps mode.

Remaining board questions: EC11 detent count/direction and QDEC filter efficacy,
physical pin/shunt/wiring validation, CPU scheduling under load, pool/heap and
input/LVGL/console stack margins. Require zero transport errors and queue drops
in normal use. INPUT reports the input stack's minimum free bytes out of 2048.
No new chip workaround was discovered beyond reference chip-limit #14, so no
duplicate chip-limits entry was added. The independent mode/heat controls are
POC setpoints and do not implement heater safety or persistence.

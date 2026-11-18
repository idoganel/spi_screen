# Board benchmarks

## F4: window commands and wire rate (board #2X, 2026-11-18)

Same board, panel, pack (PSRAM, retained) and 40 MHz SPI for both images;
Wi-Fi not joined. "Before" is the A5c image (`6419b5c`), "after" is F4.

**Raw wire rate** (`LCD RAW 100`, F4 image; pre-filled buffers, no rendering):

| Mode | win=frame frame_us / wire % | win=band frame_us / wire % | window_us (command / continued) |
|---|---:|---:|---:|
| dmem16 | 23,302 / 98.87 | 23,308 / 98.85 | 30 / 5 |
| dtcm8 | 23,285 / 98.94 | 23,300 / 98.88 | 24 / 4 |
| dtcm8c | 23,285 / 98.94 | 23,300 / 98.88 | 25 / 4 |

Theory is 23,040 us per frame. The SPI DMA itself runs at ~99% of the wire
(doom M3.3c: 99.4%), so HWCSN is doing its job. A real window (CASET/RASET/
RAMWR by polled FIFO writes) now costs ~25 us instead of five DMA round trips.
A continued window costs ~4 us, so a window per band is free.

`LCD BENCH` stays at ~89%: 25,713 us before and after for dtcm8, because its
first band's render (~2.2 ms) is never overlapped with DMA. It measures
render+transport, not the wire.

**Before / after:**

| Metric | Before | After |
|---|---:|---:|
| `LCD BENCH 100` dtcm8 / dmem16 frame_us | 25,837 / 26,204 | 25,713 / 25,938 |
| `LV SCENE full`, `LV BENCH 5` fps dtcm8s / dtcm8c / dmem16 | 37.4 / 35.6 / 35.2 | 39.3 / 37.4 / 39.0 |
| `LV SCENE full` idle % dtcm8s / dmem16 | 56 / 46 | 60 / 54 |
| `LV SCENE fan` sweep dtcm8s fps | 55.4 (long `LV STATS` window) | 60.2 (`LV BENCH 5`) |
| `ASSET PLAY av_motion` idle % / video decode avg us | 61 / 11,196 | 65 / 10,885 |
| A/V clips late / underruns / offset max ms | 0 / 0 / 27 | 0 / 0 / 26 |

All four A/V clips stayed clean (0 late, 0 dropped, 0 underruns, offsets
0/2/25 ms and 20/23/26 ms). `LCD SPEED 20000000` / `40000000` with `LCD TEST`
gave a correct picture. The remaining full-scene limit is the wire
(23.0 ms of 25.5 ms per frame) plus the first band's render.

Board #2X (CC35x1E ET, 160 MHz), SPI1 at 40 MHz, 240x240, LVGL 9.6.0, two
34-row draw buffers (16,320 B each). **No panel attached** during these runs:
SPI timing is real, pixels were not checked by eye. Each row is `LV BENCH 10`
(10 s per mode after a 256 ms warm-up). `render_us` excludes flush/wait time;
`wait_us` is time blocked waiting for the previous band's DMA.

## 2026-11-17, F2 image

### Default build (`LVGL_OPT=-Oz`, `LVGL_FAST_MEM=1`)

| Scene | Mode | FPS | render µs | wait µs | swap µs | LVGL task busy |
|---|---|---:|---:|---:|---:|---:|
| fan | **dtcm8s** | **54.5** | 12,313 | 566 | 0 | 82.6% |
| fan | dtcm8c | 54.1 | 12,332 | 567 | 153 | 83.1% |
| fan | dmem16 | 52.4 | 12,826 | 537 | 0 | 85.7% |
| full | **dtcm8s** | **38.2** | 7,513 | 16,607 | 0 | 36.5% |
| full | dtcm8c | 36.4 | 7,515 | 16,605 | 1,269 | 39.4% |
| full | dmem16 | 36.3 | 9,349 | 14,953 | 0 | 45.7% |

Fan scene: ~2.9 bands and ~13.8 KB per frame. Full scene: 8 bands, 115,200 B
per frame (wire theory 23.0 ms = 43.4 FPS ceiling).

### Build variants (dtcm8s)

| Build | fan FPS | fan render µs | full FPS | full render µs | image |
|---|---:|---:|---:|---:|---:|
| `-Oz`, FAST_MEM=0 | 52.2 | 13,317 | 37.3 | 8,469 | 286,472 B |
| `LVGL_OPT=-O2`, FAST_MEM=0 | 52.6 | 13,300 | 37.8 | 7,730 | 356,584 B |
| `-Oz`, FAST_MEM=1 (default) | 54.5 | 12,313 | 38.2 | 7,513 | 287,736 B |

### Findings

- **dtcm8s is the best mode** in both scenes: +4% FPS on the fan scene and +5%
  on full frames over dmem16. Rendering into DTCM is ~20% faster than into
  DMEM on full frames (7.5 vs 9.3 ms), and 8-bit frames avoid the 8/16-bit
  switch. LVGL's native `RGB565_SWAPPED` rendering costs nothing extra; the
  CPU swap pass (`dtcm8c`) costs ~1.3 ms per full frame.
- **Full frames are wire-bound** (wait 16.6 ms of a 26 ms frame). Only a
  faster bus would help; 40 MHz is SPI1's maximum.
- **The fan scene is render-bound**: ~12 ms of CPU for ~14 KB of changed
  pixels (~140 cycles/pixel). Compiler level barely matters and CRAM
  placement gives 7%, so the cost is in what the scene draws (anti-aliased
  arcs, 48 px font redraws, the fan icon), not in memory or code fetch.
  Profiling which draw tasks dominate is the next step.
- Memory at runtime: LVGL pool high-water 7,900 / 65,536 B; LVGL task stack
  min free 9,184 / 12,288 B; console stack min free 2,720 / 4,096 B; RTOS heap
  free 12,056 B; DTCM free 11,751 B.

## F2b host experiments (2026-11-17)

**Built, host-measured; awaiting board confirmation.** MSVC 19.51 Win32 Debug,
LVGL 9.6, RGB565_SWAPPED, two 34-row buffers, overlay hidden. Each run measures
4000 requested frames at deterministic 16 ms demo steps (64 simulated seconds,
eight complete demo cycles), excluding the initial full render. `render_us`
includes synchronous capture and Windows draw-worker scheduling, excludes the
scene update, and has no SPI wait. Realistic includes steps with no redraw.
These are host wall times, not estimates of M33 cycles or actual-render-only
board averages. The target retains its render-event frame count and timer.

The reference executable uses the original `ui_fan.c` with the new profiler
and demo infrastructure. Matched measurements have LV_PROF=1 with capture
inactive (`--bench`), then active (`--prof`). Medians of three independent
4000-frame runs, with all samples in `build/f2b/host-metrics.json`:

| Scene/profile | Original UI, hooks inactive | Optimized UI, hooks inactive | Reduction | Optimized normal LV_PROF=0 |
|---|---:|---:|---:|---:|
| fan / sweep | 408.63 us/frame | 255.36 us/frame | 37.5% | 239.80 us/frame |
| fan / realistic | 161.31 us/frame | 90.59 us/frame | 43.8% | 88.21 us/frame |

An initial original normal-build sweep run was 387.51 us/frame. All matched
reference/optimized captures have identical frame cadence. Sweep bands/frame
stay **2.798**, payload 12,974.736 -> 12,971.808 B/frame; realistic payload
3,361.496 -> 3,357.944 B/frame. The gain comes from less work on essentially
the same dirty pixels, rather than slowing the animation or shrinking text.

### Profiler tables

Rows below come from the median active sweep captures:
`build/f2b/reference_active-sweep-1.txt` (487.71 us/frame) and
`build/f2b/optimized_active-sweep-3.txt` (300.73 us/frame). Both report
**overflow=0, mismatches=0**. Each table is the top 15 inclusive times in
descending order. Self time excludes nested scopes. Inclusive values overlap;
main/worker wall times also overlap. In particular, Windows worker wait is
not a drawing operation and is not portable CPU work. Its reduction follows
the decrease in draw tasks. Percentages are of measured render/capture time,
not total-system CPU utilization.

| Before tag | Inclusive us/frame | Calls/frame | Self us/frame | Self % render |
|---|---:|---:|---:|---:|
| lv_display_refr_timer | 486.79 | 2.000 | 40.36 | 8.28 |
| refr_invalid_areas | 444.62 | 1.000 | 7.23 | 1.48 |
| lv_obj_redraw | 243.89 | 36.374 | 79.42 | 16.28 |
| execute_drawing | 224.42 | 13.598 | 88.08 | 18.06 |
| lv_draw_dispatch_wait_for_request | 205.39 | 10.749 | 205.39 | 42.11 |
| refr_area | 168.54 | 2.798 | 0.98 | 0.20 |
| refr_configured_layer | 167.24 | 2.798 | 9.03 | 1.85 |
| refr_obj_and_children | 158.21 | 8.394 | 5.06 | 1.04 |
| lv_draw_sw_line | 68.66 | 2.880 | 45.75 | 9.38 |
| lv_draw_sw_blend | 67.01 | 258.148 | 67.01 | 13.74 |
| lv_draw_dispatch | 63.43 | 24.348 | 5.84 | 1.20 |
| lv_draw_dispatch_layer | 55.46 | 24.348 | 7.99 | 1.64 |
| dispatch_cb | 41.88 | 24.348 | 4.19 | 0.86 |
| SW | 39.33 | 41.168 | 6.55 | 1.34 |
| lv_draw_sw_label | 38.45 | 2.216 | 7.03 | 1.44 |

| After tag | Inclusive us/frame | Calls/frame | Self us/frame | Self % render |
|---|---:|---:|---:|---:|
| lv_display_refr_timer | 299.91 | 2.000 | 40.10 | 13.33 |
| refr_invalid_areas | 258.10 | 1.000 | 5.09 | 1.69 |
| lv_obj_redraw | 214.72 | 33.164 | 71.26 | 23.70 |
| refr_area | 149.19 | 2.798 | 1.02 | 0.34 |
| refr_configured_layer | 147.86 | 2.798 | 8.17 | 2.72 |
| refr_obj_and_children | 139.69 | 8.394 | 6.97 | 2.32 |
| execute_drawing | 104.77 | 9.686 | 47.69 | 15.86 |
| lv_draw_dispatch_wait_for_request | 56.56 | 6.962 | 56.56 | 18.81 |
| lv_draw_dispatch | 43.89 | 16.648 | 4.14 | 1.38 |
| lv_draw_dispatch_layer | 38.05 | 16.648 | 5.50 | 1.83 |
| lv_draw_sw_label | 36.23 | 2.216 | 7.00 | 2.33 |
| lv_draw_sw_blend | 33.66 | 88.182 | 33.66 | 11.19 |
| lv_draw_finalize_task_creation | 29.66 | 9.686 | 3.00 | 1.00 |
| dispatch_cb | 28.66 | 16.648 | 2.93 | 0.98 |
| lv_draw_unit_draw_letter_internal | 27.99 | 15.652 | 11.68 | 3.88 |

The arc/mask/fill functions have no separate built-in timing scopes in 9.6;
their own work is charged to `execute_drawing`. Reading the renderer and
changing only cover geometry links the first gain to arc work behind text:
the opaque-island experiment reduces execute self time 88.24 -> 48.78 us/frame
while label inclusive time stays about 39 us. This is an inference from a
controlled UI change, not a direct arc-only timestamp. The large font is not
the dominant cost: it remains unchanged and label calls/frame stay 2.216.
The other clear cost is the three rounded lines: the atlas eliminates the
`lv_draw_sw_line` tag and reduces blend calls 258.148 -> 88.182 overall.

Realistic active captures fall 219.15 -> 129.29 us/frame. Before changes,
rounded lines alone cost 61.60 us/frame at 2.628 calls/frame in the initial
realistic profile (`before-realistic-prof.txt`); the atlas removes those calls
even when text and arc values are held. Full raw captures for both profiles
are `build/f2b/{reference,optimized}_active-{sweep,realistic}-{1,2,3}.txt`.

### Attempts, in order

Single-run numbers here are the exploratory measurements used to decide each
change; the three-run medians above are the final matched comparison.

| Attempt | Before -> after host us/frame (sweep) | Decision / reason |
|---|---:|---|
| Opaque 120x164 content island at (60,51), same background as screen; move labels/heat inside with identical screen coordinates | 405.38 -> 337.41 | **Kept.** Cover search can stop before the large arc on text-only invalidations. Blend calls 258.148 -> 191.312; draw tasks 13.598 -> 11.666/frame. |
| Pre-render the existing rounded fan blades at all 120 integer phases into transparent 36x36 A8 frames; one image draw instead of three lines | 337.41 -> 244.39 | **Kept.** Removes mask/rounded-line setup and two task submissions. Blend calls 191.312 -> 88.182. Costs 155,520 B flash constants; no runtime rotation, atlas allocation or DMA from flash. |
| Reduce band height to 20 rows after both changes | 244.28 (34 rows) -> 256.67 | **Rejected.** More bands (3.160/frame) and slower render/capture. |
| Reduce band height to 7 rows after both changes | 244.28 (34 rows) -> 325.18 | **Rejected.** 5.236 bands/frame, repeated task setup; no payload reduction. |

Rounded arc ends were already disabled after style removal. Fonts, arc width,
colours and complex rendering stay unchanged. Shadow cache cannot help a
scene with no shadows. Circle-cache/layer-size tuning and changing font bpp
were not tried after the above gains. The 9.6 assembly backends available in
`src/draw/sw/blend/` are Helium, NEON, SVE2 and RISC-V V; none matches this
Cortex-M33 without Helium. No vendor code or Cortex-specific replacement was
introduced. `LV_DRAW_SW_COMPLEX` remains necessary for the arc/rounded fills.

### Profiler overhead and memory

**Choice: build switch, default OFF.** The normal binary's map contains no
`draw_prof_*` symbols. LVGL expands disabled hooks to no operations; there is
no per-frame profiler branch, timer call or accumulator storage. Measured
optimized OFF vs compiled-in/inactive is 239.80 vs 255.36 us/frame sweep
(+6.5%), and 88.21 vs 90.59 realistic (+2.7%). Active capture is 300.73 / 129.29
us/frame respectively (+25.4% / +46.6% over OFF). Thus even inactive hooks are
not free enough to enable normally. These are host overheads including worker
context selection; the board must measure its own overhead.

Clean target builds both sign successfully with **0 project and 0 SDK/generated
warnings**, and pass the F2 placement/slot audit:

| Artifact / region | F2 default FAST_MEM=1 | F2b normal LV_PROF=0 | F2b diagnostic LV_PROF=1 |
|---|---:|---:|---:|
| Signed application | 287,736 B | 444,072 B | 452,628 B |
| DTCM used | 53,784 B | 53,828 B | 53,836 B |
| DMEM used | 152,848 B | 154,896 B | 158,760 B |
| CRAM used | 14,280 B | 13,848 B | 13,960 B |
| PSRAM used | 0 B | 0 B | 0 B |

Normal RAM changes are +44 B DTCM and +2048 B DMEM (larger console response
for the six-row fan bench). The diagnostic accumulator adds **3864 B DMEM**
and 8 B DTCM over normal; CRAM adds 112 B. Band buffers, 64 KiB LVGL pool,
12 KiB LVGL task stack and 16 KiB RTOS heap are unchanged. The opaque object
uses the existing LVGL pool; its runtime high-water needs board measurement.
The diagnostic image has 2,664,428 B spare in the 3,117,056 B physical app slot.
Evidence: `build/f2b/default-memory.json` and `build/fw/memory.json` (diagnostic
image is left built for review).

### Look and verification

Before/after BMPs under `build/f2b/`: `before-{0,1234,2000,4000,4800}.bmp`;
`atlas-{0,2000,4000}.bmp`, `after-{1234,4800}.bmp`. At these five times only
4/7/4/4/11 pixels differ, all inside the icon bounds, maximum channel change
8/255 (one RGB565 red/blue quantization step). **Every pixel outside the icon
is identical**, including labels, layout, ring, heat indicators and colours.
`compare_images.py` records/checks this comparison. Files are build artifacts.

`check.ps1 -Clean` (normal) and `check.ps1 -Profile` pass 6/6 simulator/common
tests and 4/4 firmware helper tests. Coverage retains deterministic and swapped
format-equivalent dumps, adds realistic dumps and analytic held-speed rotation,
profiler active/disabled options, pointer keys/nesting/wrap/overflow, console
validation and idle-task accounting with tick wrap. Both clean firmware
variants pass signing/audit; `flash.ps1 -DryRun` validates the manifest only.
No hardware, network, secret files or git writes were used. The direct CMake
build attempt hit restricted per-user SDK discovery; the repository's plain
check script supplies installed SDK/toolset paths and passes.

### Board commands to confirm

First use the diagnostic image to rank tags (COM17, 115200 baud, 8N1, no flow
control). Close other COM17 consumers before flashing; no probe session:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -Clean -MakeVariables LV_PROF=1
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -Serial LS4205DO
```

```text
LV PERF 0
LV SCENE fan
LV MODE dtcm8s
LV DEMO sweep
LV PROF 10
LV DEMO realistic
LV PROF 10
LV BENCH 10
MEM
```

Expect top-15 tables with positive times and zero overflow/mismatches. There
should be no `lv_draw_sw_line` work. The fan bench prints **six rows**: sweep
then realistic, dtcm8s/dtcm8c/dmem16 in each, including independent `idle_pct`
and `task_busy_pct`. It restores the selected demo/mode/perf. At realistic
0% the icon stops; otherwise it rotates continuously while values hold for
one second. Check the panel in all three modes for matching colours and
complete updates, especially the transparent icon over the top of the ring.

Then measure actual performance with hooks compiled out:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -Clean
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -Serial LS4205DO
```

```text
LV PERF 0
LV SCENE fan
LV BENCH 10
LV DEMO realistic
LV STATS
LV PROF 1
LV SCENE full
LV BENCH 10
MEM
```

Wait at least two seconds between DEMO and STATS. Normal `LV PROF` must print
the disabled/rebuild message. Compare normal sweep dtcm8s against F2's
**12,313 render us, 54.5 FPS, 82.6% task busy** above: render cost should fall;
the host percentage is not a promised M33 speedup. Compare realistic to sweep
using idle_pct as the direct scheduled CPU headroom measure (1 ms resolution,
ISR time can be charged to idle). Full must remain eight bands/115200 B per
frame, below the 43.4 FPS wire ceiling. Require errors=0, positive pool/heap
free space, pool high-water below 65536 and LVGL stack minimum free >=1024 B.
Record timing/idle and runtime memory before accepting the board result.

## F2b board confirmation (2026-11-17, board #2X, normal build, `LV BENCH 10`)

| Demo | Mode | FPS | render µs | wait µs | swap µs | LVGL busy | system idle |
|---|---|---:|---:|---:|---:|---:|---:|
| sweep | dtcm8s | 61.9 | 7,597 | 958 | 0 | 64.4% | 37% |
| sweep | dtcm8c | 61.8 | 7,575 | 962 | 145 | 65.1% | 37% |
| sweep | dmem16 | 60.7 | 7,877 | 929 | 0 | 68.9% | 32% |
| realistic | dtcm8s | 51.0 | 4,356 | 526 | 0 | 25.6% | 77% |
| realistic | dtcm8c | 51.0 | 4,354 | 526 | 44 | 25.8% | 76% |
| realistic | dmem16 | 50.9 | 4,459 | 515 | 0 | 27.5% | 73% |

Sweep render 12,313 → 7,597 µs/frame (**−38%**, host predicted −37.5%); FPS is
now at the 16 ms `LV_DEF_REFR_PERIOD` cap (62.5). Realistic leaves **77% of
the CPU idle**. Runtime: pool high-water 8,032 B, LVGL stack min free 8,624 /
12,288 B, DTCM free 11,707 B, errors 0.

`LV PROF 10` on the board (LV_PROF=1 build) still shows `lv_draw_arc` at
~2.8 ms/frame inclusive in **realistic** mode, where the arc value changes only
once a second: the spinning fan icon sits over the arc's area, so the arc is
re-rendered under it every frame. `lv_obj_redraw` self time (~2.5 ms sweep,
~1.2 ms realistic) is LVGL object/style overhead. Both are candidates if more
idle CPU is needed (e.g. move the icon off the arc, or give it an opaque
backing like the text island).

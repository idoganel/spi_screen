# CPU1 · Where the CC35xx demo spends avoidable CPU

| Rank and finding | Scenario | Estimated M33 points saved | Confidence | Size |
|---|---|---:|---|:---:|
| C1 · Stop redrawing the arc under the fan | Idle UI, steady nonzero RPM | 10–16 | Medium | M |
| C2 · Compute each pack payload CRC once | Wi-Fi pack upload at 600 KB/s | 6–10 | Medium | M |
| C3 · Reuse the constant SIV associated-data prefix | Verify or install at 250 KB/s | 4–9 | Low | M |
| C4 · Sleep through the last part of each silent frame | Video without audio, on time at 30 fps | 3–5 | High | S |
| C5 · Copy matching stereo PCM in spans | `v_real` with 44.1 kHz PCM16 stereo | 2.5–4 | Medium | M |
| C6 · Combine the split flash page | Install only, 190 KB/s | 0.5–2 | Low | L |
| C7 · Send the first 4,080 payload bytes together | Verify or install at 250 KB/s | 0.6–1.3 | Low | S |
| C8 · Keep one decrypted record in DMEM | Verify or install at 250 KB/s | 0.6–1.2 | Low | M |
| C9 · Back off empty UART reads | Idle UI, no console job | 0.3–0.8 | Medium | S |
| C10 · Park the audio worker between streams | Idle after first audio use | 0.2–0.7 | Low | S |
| C11 · Stop sampling unused LED colours | Video with OFF, RUN or TEST | 0.15–0.3 | Medium | S |
| C12 · Skip empty display passes and paused wakes | Static UI or video | 0.05–0.3 | Low | S |
| C13 · Reuse Wi-Fi status and format only on demand | Joined, idle Wi-Fi | 0.01–0.06 | Low | S |

**First measure the fan at rest and turning.** The reported 30% is plausible for a moving icon. The source predicts that `lvgl` pays most of it. During playback `lcd_console` takes over the display. If the tach is stopped and `lcd_console` really takes 30%, C1 explains **zero** of that result. For the normal 33% A/V demo, try C5 first. For the roughly 70% combined demo, measure C3 and C7 at matched receive rates. C2 applies to uploading the media pack, independently of SIV2.

## Reading the estimates

This is a source audit of `3191dec` for board #2X, the 16 MB `CC35_DEMO=1` configuration and the owner's 0.6.0.7 scenarios. Board evidence below comes from earlier runs in this repo. **No new board measurements.** Ranges rank conditional opportunities by approximate midpoint, with confidence in the *saving*. High means the timed loop itself bounds most of the work, medium has a relevant board measurement, low needs a cost assumption. S means a local change, M a path with state or format tests, L a change across the SDK boundary. All fixes are proposals.

One percentage point (pp) at 160 MHz buys 10 ms/s or 1.6 million cycles/s. At 30 fps that is 333 µs/frame. At 59 fps it is 169 µs/frame. KB/s here is decimal. Compare equal work per second. A faster uncapped transfer can keep busy CPU constant while reducing CPU per MB. Avoid summing the rows. Several workloads are mutually exclusive and timers include preemption, driver waits and overlapping DMA.

- The panel computes `100 − 100 × Δidle_ticks / Δt_ms` every 500 ms or 250 ms while recording. Idle is counted at switches in 1 ms ticks. Periodic sub-tick work can bias that figure. Use the `SYS CPU task=IDLE` row and the named tasks over longer windows as a second measure. The final `idle_pct` is integer tick accounting. Task runtime uses extended RTC counts scaled by 8 µs in the formatter, with coarser actual resolution. ISR time can land on the interrupted task, even IDLE. Check `window_ms`, `unaccounted_us` and registry overflow. See `docs/demo-qa.md:14–65`, `idle.h:7–10,25`, `idle.c:21–36`, `prof.c:9–14`, `sys_stats.c:394–474` and `tools/demo_gui/protocol.py:184–196,271–279`.
- UI means `lvgl`. Video includes `lcd_console` and `audio` even while reading commands. Wi-Fi includes `http`, where verification and installation actually run. A quiet Update category says little about cryptography. At 250 KB/s an older T1 run attributed 23–25 pp to `http`, 11 to transport and 3.3 to TCP/IP (`docs/benchmark-experiments.md:298–311`). That split is a useful scale for the extra ~37 pp, subject to the current link and image.
- Bare target filenames below are in `platform/cc35xx/`. SDK paths start at `C:/ti/simplelink_wifi_sdk_10_20_00_39/source/ti/`. LVGL paths start at `third_party/lvgl/src/`. Letters in **Measure** refer to the exact commands below. All comparisons retain the same LEDs, network, media source, rate and instrumentation unless explicitly varied.

## C1 · The transparent rotor exposes an expensive static arc

**Idle UI, moving, 10–16 pp, medium, M.** Boot selects fan/live and hides and pauses the performance overlay (`lvport.c:455–481`). Every 250 ms the feed supplies measured RPM and duty. Between feeds the filter and angle advance with elapsed time (`lvport.c:205–233`, `ui/ui_demo.c:7–13,32–51`). At 3,160 RPM the icon moves `720 × 3160 / 4900 ≈ 464°/s`, about 8° every 17 ms. The sprite repeats every 120°. Once the tach settles at zero, the filter reaches zero and equal phases stop invalidating. `LV DEMO off` still rotates from the selected speed. Use live with measured zero RPM for the static control.

The 226×226 arc has 11 px strokes. A 36×36 A8 sprite sits in a transparent 40×40 object at (100,12) over the arc. Labels already have an opaque island and the setters check for changes (`ui/ui_fan.c:109–131,147–166,184–190,209–268`). Even a phase-only dirty rectangle needs the pixels below. LVGL's cover search, arc drawing and software masks still run on that clip (`core/lv_refr.c:470–506,1075–1078`, `widgets/arc/lv_arc.c:869,885`, `draw/sw/lv_draw_sw_arc.c:64,185`). A typical icon-only update moves 3,200 B, about 0.64 ms on 40 MHz SPI. Full-screen invalidation belongs to a different scene (`ui/ui_bench.c:32–42`).

`config/lv_conf.h:42–45` sets 16 ms. `lvport.c:294–337,494–507` also paces to 16 ms and normally waits one queue tick between frames. That gives about 59 light iterations/s in live and up to 62.5 in the inner benchmark. Actual renders depend on dirt. The panel init (`st7789.c:85,737–752`) gives no measured scan rate or TE synchronization. Host submissions at 61 fps cannot establish how many distinct frames the glass shows.

**Evidence and estimate.** `docs/benchmarks.md:309–331` reports 4,356 µs render at 51 fps realistic and 7,597 µs at 61.9 fps sweep. A separate board profile found ~2.8 ms inclusive in `lv_draw_arc` even in realistic with one value change/s. That is `2.8 × (51…59) / 10 = 14.3…16.5` pp gross. Allow for a backing blit, occasional rebuilds and profile differences. `docs/hardware-profile.md:11–16` had realistic at 30.3% `lvgl` and 1.7% console. With the fan disconnected, an earlier live build showed 96.98% idle and 0.84% console with LEDs off (`docs/led-poc.md:159–185`).

**Fix and risk.** Give the icon an opaque, exact rendering of its backdrop including the current arc segment, then overlay the alpha sprite. A 40×40 RGB565 tile costs 3,200 B. Rebuild on duty, style, scene or pixel-format changes. Preserve correct clipping on larger invalidations. Verify actual cover elimination, colour order and pixels near the top of the ring. A flat rectangle would cut out the arc. Keep DMA on the existing bands. Reducing icon cadence to 30 Hz is a separate smoothness trade, excluded here.

**Measure F and B.** Compare `lvgl` runtime per drawn frame, `render_us`, `bytes/frame` and total busy at equal RPM and fps. Expect similar bytes, fewer render cycles, no errors or missing arc pixels. Sweep changes the arc constantly and should gain less. If static draws continuously, record the scene, demo, tach and changing labels before attributing the load.

## C2 · The HTTP worker runs two CRC recurrences over each payload

**Pack upload, 6–10 pp at 600 KB/s, medium, M.** `web.c:328–351` and `assets/asset_http.c:166–188` copy to PSRAM, then feed CRC from the stored bytes. `assets/asset_pack.c:53–58,72–118,202–232,258–261` walks each chunk for the whole CRC and its payload portions again for entry CRCs. A 6.3 MB pack drives nearly 12.6 million byte updates. UPL1 already moved that work out of the console. The 2.6 s LED freeze is fixed (`asset_player.c:1036–1044`, `docs/TODO.md:46–69`).

On 0.6.0.7 the three `crc_ms` readings were 2,358 / 2,176 / 2,296 with `finish_ms` around 11.4. That is 345–374 ms/MB elapsed. Removing half at 0.6 MB/s gives `(345…374) × 0.6 / 2 / 10 = 10.4…11.2` pp of elapsed time. Discount preemption, different cache hit rates between passes and the combine cost. The observed link varied from 451 to 736 KB/s.

**Fix and risk.** Compute header/table CRC once with bytes 28–31 zeroed. Combine the locally computed entry CRCs in order using exact byte lengths and the same CRC32 initial/final conventions. Keep both comparisons. Never derive the answer from CRCs supplied by the sender. Validate contiguity, bounds, splits inside fields and coverage, with a full fallback for malformed layouts to preserve rejection behaviour. Keep retained-pack rechecks. Staying on the stored bytes preserves the current check after copy.

**Measure P.** Compare `http` µs/MB and `crc_ms`/MB, plus `finish_ms`, upload rate, LED gaps and errors. Aim to approach one pass while retaining a short finish. Test damaged payload, table and whole CRC offline too. `packpush.py` rejects corrupt input locally.

## C3 · The first two CMACs are identical across a transfer

**Verify or install, 4–9 pp at 250 KB/s, low, M.** The 64-byte SIV2 header is fixed for a transfer. At full rate, `250000 / (4096 + 16) = 60.8` full records/s ignoring the header and final short record. Each arrives in aligned DMEM (`common/ota/siv_ota.h:12–28`, `common/ota/siv_ota.c:45–86`, `ota/ota_verify.c:54,275–308`). `firmware/siv_demo/core/siv_update.c:48–74,84–108` passes that same header and an eight-byte position as two associated-data strings for every record. Each record gets one in-place decrypt update.

Here is the successful full-record path inferred from `firmware/siv_demo/core/siv.c:40–132,146–175,194–202` and `firmware/siv_demo/siv_hsm.c:23–117,120–143,196–222`. Counts are **predicted mailbox submissions**, pending a board trace.

| Operation | Data lengths per submission, B | Data submissions | Asset management |
|---|---|---:|---:|
| CMAC of one zero block | 16 | 1 | 5 |
| CMAC of header | 48 + 16 | 2 | 5 |
| CMAC of position | 8 | 1 | 5 |
| CMAC of plaintext with final S2V adjustment | 16 + 16 + 4,048 + 16 | 4 | 5 |
| CTR with record tag as IV input | 4,096 | 1 | 0 |
| **Total** | | **9** | **20** |

- For each nonempty segmented CMAC the plaintext-key path creates and loads a key asset, creates a temporary asset and deletes both on completion. See SDK `drivers/aescmac/AESCMACXXF3.c:904–937,1592–1652,1758–1787,1829–1899,2107–2156,2245–2257,2291–2316`. The five asset operations explicitly poll (`1965–1973,2024–2032,2086–2093,2197–2204`, delete called twice). The demo compiles the generated cleanup adaptation (`firmware/cc35xx/makefile:382–389`, `docs/software-limitations.md:473–488`). The same submissions appear in `build/mb16/0.6.0.7/ota_sdk/AESCMACXXF3.c:1788,1972,2031,2093,2201`.
- CTR sends aligned internal buffers in one operation and finalizes zero remaining bytes. The cleanup lock clears token buffers without submitting more work (SDK `drivers/aesctr/AESCTRXXF3.c:1473–1489,1535–1568,1609,1731–1740`). Data calls also poll in this image (`firmware/siv_demo/siv_hsm.c:265–275`, SDK `drivers/cryptoutils/hsm/HSMXXF3.c:1782–1802`). V2 switched configurable waits to blocking. B3 peak at the cap went from 39–40% to 40–41%, uncapped throughput fell (`docs/benchmark-experiments.md:128–161`). This leaves the forced polls and setup work in place. It cannot establish zero polling cost.

The first two rows repeat 13 submissions after record zero, ~790/s. The old 24 pp `http` budget implies `240 ms / 60.8 ≈ 3.95 ms` per record, or 136 µs/submission if *all* HTTP time were split equally. Small operations should cost less than that average. Assuming 50–110 µs of CPU each gives `790 × (50…110) / 10000 ≈ 4–9` pp. This assumption dominates the uncertainty. Time saved by the first two rows must be about 0.66 ms/record to reach 4 pp.

**Fix and risk.** Compute the exact S2V state through the header once per accepted transfer and copy its 16 bytes into each fresh context. Bind its lifetime to that key and header. Clear on completion, cancellation and all errors. Keep the position, final-record handling, per-record CTR, full tag comparison, authentication before any FWU use and SDK cleanup. Retain the generic path as a reference for interoperability tests. Retain the existing SDK locks. The HSM/I2S concurrency concern is unconfirmed (`docs/software-limitations.md:493–514`). Include the combined load in regression tests.

**Measure U then V+U.** Compare `http runtime_us / chunks` and `ms_crypto / chunks`, then total busy at equal `kb_s`. Confirm early and late bad tags fail and the next clean transfer passes. Test each of C3, C7 and C8 separately. For a later instrumented build, count HSM calls and accumulate time by stage in RAM, reporting once after completion. The current JSON gives no per-call split.

## C4 · Silent playback spins to the deadline

**Video without audio, 3–5 pp, high, S.** `asset_player.c:243,545–558,605–637,650–673` delays only when more than 2 ms remain, then sleeps for `floor(remaining_ms) − 1` ticks. When at most 2 ms remain the priority-8 task repeatedly reads the cycle clock, issues barriers and converts elapsed cycles using a 64-bit divide (`prof.c:23–48`). `taskYIELD()` comes *after* the deadline. Yielding again would still leave lower-priority work waiting while the task is ready (SDK `../third_party/freertos/tasks.c:1301–1320,2839`).

On a 30 fps clip with slack and no preemption, ~1–2 ms of polling per frame costs 3–6 pp, typically `1.5 × 30 / 10 = 4.5`. Some of it can disappear under interrupts or late frames. `av_player.c:139–162,270–281` checks the audio clock and blocks a tick when early. C4 saves zero on that branch.

**Fix and risk.** Block to a tick near the absolute deadline with fractional time carried forward, or use a one-shot wake notification if the extra tick of jitter matters. Preserve catch-up and held-frame timestamps. Avoid accumulating a rounded 33 ms period. Test stop/upload response and long playback for drift.

**Measure V, silent row.** Compare `lcd_console` µs/frame and IDLE, keeping `achieved_fps` near 30. Check `late`, `gap_us_p99`, `gap_us_max` and `over50`. A/V is the control. A decrease bought with skipped frames fails the test.

## C5 · Already-interleaved stereo PCM goes through the generic decoder

**A/V, 2.5–4 pp, medium, M.** The measured `v_real` is 44.1 kHz PCM stereo (`docs/benchmark-experiments.md:615–616`). Confirm the selected pack. `assets/asset_audio.c:13–17,94–135` initializes a pair, selects the codec, reconstructs two little-endian signed samples and writes the same layout back, one pair at a time. `av_player.c:50–100` handles looping, recovery seek, padding and the stop fade. `audio_i2s.c:70–75,251–267` times the source callback into the four-block DMEM ring.

At 44,100 pairs/s that is 88,200 sample conversions and 176,400 B/s into `44100 / 256 ≈ 172` fills/s. With one source block per video frame, roughly 202 contiguous spans/s suffice. An earlier 3,600-frame run recorded `audio_decode_us_per_video_frame=1544` (`tests/fixtures/demo_gui/pre1/console.log:265`). That is 4.63 pp of callback elapsed time, ~168 cycles/pair, including preemption. Removing an estimated 55–85% gives 2.5–3.9 pp. As a cross-check, the 77 post-install task deltas in that fixture (lines 95–264) give `141344 / 2450599 = 5.77%` for audio and `635662 / 2450599 = 25.94%` for the player. Those include other work.

**Fix and risk.** On little-endian builds, copy validated stereo PCM16 spans up to the smaller of output space and remaining block pairs. Advance the existing cursors and keep the mono, IMA, short final block, seek and ramp paths. Test byte-exact output across loop boundaries. The CPU still copies from PSRAM into owned internal memory before DMA.

**Measure V then V+U.** Compare `audio` runtime/frame, `audio_decode_us_per_video_frame` and `audio_refill_us_max`. Check `min_ring`, offsets, underruns, recoveries, I2S errors and frame gaps. Ensure left/right and the last samples of each loop sound right.

## C6 · Adjacent install records program the same boundary page

**Install only, 0.5–2 pp, low, L.** `firmware/siv_demo/core/siv_update.c:89–108` and `firmware/siv_demo/app/siv_fwu.c:145–175` send authenticated chunks through PSA FWU. SDK `utils/FWU/psa_fwu.h:65,89–92,122–125,217–220` and `utils/FWU/psa_fwu.c:934–960` translate an ordinary image offset to `4096 − 4 − 16 + offset` (generated `build/mb16/0.6.0.7/ota_sdk/psa_fwu.c:927`). For multiples of 4,096 the page offset is 236.

SDK `drivers/xmem/XMEMWFF3.c:1072–1107,1113–1160` performs a 256 B read, merge and write even when all bytes will be overwritten. Programming polls in `drivers/xmem/flash/FlashWFF3.c:163–196,597–599`. A 4,096 B record covers `20 + 15 × 256 + 236` bytes in **17** page jobs. Its last page reappears as the next record's first. Saving one job at 190 KB/s avoids ~46 jobs/s, plus ~12 KB/s each of reads and writes. The pre1 fixture (`tests/fixtures/demo_gui/pre1/console.log:88`) had `7185 ms / 1160 / 17 ≈ 0.36 ms` elapsed per job including other FWU costs. A rough 0.1–0.4 ms of CPU per avoided job gives 0.46–1.86 pp. No credit here for avoiding other full-page prereads.

**Fix and risk.** First confirm PSA permits the write sequence. Carry up to 236 authenticated bytes, complete the page with the next authenticated portion and flush the exact tail before finish. Preserve absolute offsets, manifest handling, error propagation, abort wiping and power-loss recovery. Verify first/last page, slot limit and repeat install. Avoid altering the XIP/IRQ-critical driver without TI review. Defer this behind the verify changes.

**Measure I only.** Compare `http` µs/MB, `ms_fwu` excluding start, `max_write_us` and `data_kb_s` for matched pre-erased slots. Verify-only has no flash cost.

## C7 · One contiguous payload becomes three CMAC updates

**Update, 0.6–1.3 pp, low, S.** `firmware/siv_demo/core/siv.c:86–132` handles arbitrary streaming boundaries with a 32 B tail. With the single full call in `firmware/siv_demo/core/siv_update.c:62–68` it copies 32 B, submits 16, moves 16, submits 16, submits 4,048 and keeps 16 for finalization. Each update goes through `firmware/siv_demo/siv_hsm.c:48–75` and SDK `drivers/aescmac/AESCMACXXF3.c:2245–2257,1758–1787`. Two surplus data tokens per record give `2 × 60.8 × (50…110 µs) / 10000 = 0.61…1.34` pp using C3's assumption. C3 does not remove these two.

**Fix and risk.** With an empty tail and a full aligned record, submit the first 4,080 B directly and save the last 16 for the existing final operation. Keep arbitrary splits and short inputs on the general path. Compare tags and output at boundary lengths and across split calls.

**Measure U and V+U.** Look for 100–220 µs less `http` runtime per full chunk, unchanged tag handling and no increase in `slowest_chunk_us` or A/V gaps.

## C8 · In-place CTR causes a copy back and a second plaintext wipe

**Update, 0.6–1.2 pp, low, M.** `firmware/siv_demo/core/siv_update.c:64–73,108` asks for in-place output. The input already satisfies the internal-memory check, but equality forces CTR through the distinct `s->output`, then `memcpy` back and a volatile wipe. The consumer subsequently wipes the record (`firmware/siv_demo/siv_hsm.c:11–26,153–177,225–250`, `firmware/siv_demo/core/siv.c:7–21`, SDK `drivers/aesctr/AESCTRXXF3.c:1535–1568`). The larger abort cleanup is conditional. There is no normal extra 4 KiB input bounce.

`4096 × 60.8 ≈ 249 KB/s` of copied plaintext plus two wipes of that size. Eliminating one copy and one redundant plaintext wipe at an assumed combined 4–8 cycles/B gives `249000 × (4…8) / 1.6M = 0.62…1.25` pp. This depends on the generated loop and whether a separate input clear remains necessary.

**Fix and risk.** Give the aligned DMEM output a defined lifetime through CMAC and, only on success, FWU. Keep ciphertext separate and reuse existing storage. Guarantee cleanup of sensitive buffers on every exit, including short tails and failed authentication. Check aliasing with CMAC scratch and cancellation before reuse. Do not expose unverified bytes to a consumer.

**Measure U then V+U.** Compare `http` runtime/MB, `ms_crypto`/MB and failures followed by retry. Inspect buffer lifetime and zeroization separately in tests. Timing alone cannot verify cleanup.

## C9 · Empty console reads disturb the UART RX DMA

**Idle UI, 0.3–0.8 pp, medium, S.** `firmware/cc35xx/app/main_app.c:152–170` polls a delayed reset, a zero-time service queue and one nonblocking UART byte. The empty read delays for 1 ms plus a tick, about 500 polls/s (`asset_player.c:246–249`, `asset_service.c:108–113`, `bringup.c:64–78,108–119`). SDK `drivers/UART2.c:124–141,260–286,359–365` stops and restarts RX around the ring even on a miss. `drivers/uart2/UART2WFF3.c:526–561,727–771` can change the FIFO threshold, poll the DMA state and abort/reinitialize a pending channel.

The older 0.84–1.07 pp console row (`docs/led-poc.md:180–183`) gives about 17–21 µs/poll if assigned entirely to this loop. At 100 polls/s, 400 avoided polls × an estimated 8–20 µs gives 0.32–0.8 pp. This loop is absent while the console is playing the clip.

**Fix and risk.** Back off after repeated misses to a total of ~10 ticks and drain immediately on activity. A service-queue wait with timeout can still wake promptly for HTTP work. Keep bulk loading on the fast path and respect the reset/partial-line deadlines. The 8,192 B ring (`firmware/cc35xx/spi_screen.syscfg:27`) holds just 20.48 ms at 4 Mbaud 8N1 before allowing for scheduling delays.

**Measure F, W and P.** Look for a smaller `lcd_console` row with no requests. Check repeated command responses, HTTP finish latency and loss-free serial loading before increasing the wait.

## C10 · The audio worker wakes every tick even after stop

**Idle after audio, 0.2–0.7 pp, low, S.** `audio_i2s.c:443–449,541–545` creates the priority-9 worker on demand and retains it. It times out every millisecond and calls service even when fully drained (`339–386`). Start, stop, pause, resume and completion/error paths already notify it (`179–209,496–524,597–599`). At 1,000 unnecessary wakeups/s an assumed 2–7 µs each including scheduling costs 0.2–0.7 pp. Zero before task creation.

**Fix and risk.** Wait indefinitely on notification only in the fully stopped state. Handle pending requests without a lost wake. In active operation use completion notifications with timed checks for the progress watchdog, drain and retry deadlines (`audio_i2s.c:281–293,385–440`). The four-block ring represents 23.2 ms at 44.1 kHz. Hardware can preload only two blocks or 11.61 ms (`docs/chip-limits.md:341–353`). Reuse only the predecessor of the callback transaction (SDK `drivers/i2s/I2SWFF3.c:527–532`). Keep the 50 ms drain bound and fault recovery. The estimate excludes active playback.

**Measure F before and after V.** Compare the paused `audio` row before first start and after stop. Test consecutive plays and immediate restarts. Watch acknowledgements, `min_ring`, underruns, recovery count and `AUDIO STATUS`.

## C11 · The player samples edge colours even in fixed LED modes

**Video with OFF, RUN or TEST, 0.15–0.3 pp, medium, S.** `asset_player.c:31–95,519–527,597–600` and `av_player.c:242–247` sample sent bands and publish every successful frame. `led_strip.c:106–128` can even interpolate a previous fade. The first three choices in `led_fx.c:14–26` cannot show these colours. OFF and TEST already park the strip task (`led_strip.c:236–268`).

A fully changed frame takes 16 × 16 = 256 pixel reads, 7,680/s at 30 fps, plus 112 grid checks/frame. `docs/led-poc.md:37–59,450–470` estimates 80 µs/frame, or 0.24 pp. The earlier cross-build difference of 0.35 pp is noisy. AUTO vs OFF measures the ring while both still sample. The ~1.3 pp total ring estimate is unavailable as a saving here.

**Fix and risk.** Gate both sampling and publication for plays known to stay in a fixed mode. Preserve the last ambient value if switching straight back to AUTO during its 250 ms validity matters, or defer the change. Keep AUTO sampling through temporary OTA overlays. SKIP and split-band updates need the previous sums when ambient resumes.

**Measure V.** Compare OFF before/after using `lcd_console` µs/frame and steady LED frame count. Repeat in AUTO as control. Check the ring after switching modes and through V+U.

## C12 · The display loop checks for work twice and wakes while paused

**Static UI or video, 0.05–0.3 pp, low, S.** `lvport.c:222–234,494–507` calls `lv_timer_handler` then `lv_refr_now` at every opportunity. The regular refresh timer can already have run. With `LV_USE_PERF_MONITOR=1` (`config/lv_conf.h:195`), the compile-time timer auto-pause is omitted even when the overlay is hidden (`display/lv_display.c:125`, `core/lv_refr.c:88–99,394–433,798–802`). Up to ~59 forced checks/s can repeat layout/event housekeeping. Cleared dirty lists prevent a second pixel pass. Paused, the loop still waits one queue tick then sleeps 15, ~125 timeout/delay wakes/s plus a 1 Hz pool sample.

The post-install segment of `tests/fixtures/demo_gui/pre1/console.log:95–264` has 77 task delta rows. Summing ID 4 gives `4469 / 2450599 = 0.18%` for paused `lvgl`. That bounds the historical task saving in video. For active static UI, 59 extra checks × an assumed 10–50 µs gives 0.06–0.30 pp.

**Fix and risk.** While paused, wait on the control queue until the pool deadline. For live, use one refresh owner per iteration, with a deadline for input, feed and other LVGL timers. Check phase ordering and request latency. Keep benchmark pacing consistent and retain the ability to service resume immediately.

**Measure F, B and V.** Compare paused and zero-RPM `lvgl` runtime, then moving fps, input latency, `errors` and per-frame bytes. Never count C1 arc time twice.

## C13 · The Wi-Fi worker rebuilds the same snapshot

**Joined idle Wi-Fi, 0.01–0.06 pp, low, S.** `wifi.c:163–208,226–259,276–279` wakes every second. Even `wifi_status(0)` formats the unused eight-field console line under lock. A successful status request runs `wifi_status(1)` and then `wifi_status(0)` immediately, repeating IP, RSSI (`Wlan_Get`), lwIP counters, locks and JSON. At the GUI's 2 s interval, about 0.5 extra snapshots/s and roughly one discarded string/s. Assuming 0.2–1 ms per redundant snapshot and 20–100 µs per string gives 0.012–0.06 pp. For scale, the same pre1 rows give `2890 / 2450599 ≈ 0.12%` for the entire Wi-Fi worker during playback.

**Fix and risk.** Build console text only for reports. Count a successful report as that iteration's refresh. Keep periodic snapshots, link-loss updates and lock ordering. Preserve the response and freshness of `/status`.

**Measure W.** Compare `wifi` and `transport` µs per request after subtracting quiet-window runtime. Check RSSI, link state and uptime still advance. This may fall below run-to-run noise.

## Scheduling, telemetry and the receive path

- Generated `build/mb16/0.6.0.7/syscfg/FreeRTOSConfig.h:54,68,105–107` sets a 1 kHz preemptive, time-sliced scheduler and priority-9 timer task. `bringup.h:14–25`, `web.c:427–436` and `docs/benchmark-experiments.md:298–311,354–358` put audio at 9, media at 8, transport, TCP/IP and LED at 7, stats at 4, HTTP worker/listener at 1. Media can preempt networking. A ready priority-8 spinner starves lower priorities even across ticks. `input.c:33–65` samples two buttons and the injection queue every 5 ms for debounce. `sys_stats.c:710–757` waits up to 50 ms, takes a real fan sample every 100 ms and extends the runtime counter. Cutting the tick would change pacing, drain and timeout semantics.
- The panel requests `SYS LOG 500 tasks` or `250 tasks` while recording. Between jobs it asks for `WIFI STATUS` every 2 s and `LV STATS` every 3 s while recording. `SYS CPU` at 1 Hz and `FAN STATUS` at 4 Hz are the fallback. HTTP OTA status refreshes on link changes or reboot recovery (`tools/demo_gui/workers.py:31–41,297–316,507–508,558–566,717–750`). Avoid running the GUI and a console benchmark together.
- `common/sys_metrics.c:116–142` formats 44 numeric conversions. `sys_stats.c:525–622,625–665` formats a task header and one entry per task, repeating names on change or every 20 samples. The pre1 fixture had ~507–532 B of SYS data and ~133–145 B of TASKS per sample, plus occasional ~150 B names. Allowing for newer gap/erase fields and LED gives about 700 B/sample, 1.4 or 2.8 KB/s at 2 or 4 Hz. The wire at 4 Mbaud can carry ~400 KB/s. Formatting, snapshots and task switches matter more than link capacity.
- GUI5 measured 32.0% busy during A/V with `SYS LOG 1000`, 32.5% with the panel and 33.3% with recording. The cheap snapshot suspended scheduling ~81 µs versus 4,397 µs with a 4 Hz stack scan, which pushed busy to 35.1% (`docs/benchmark-experiments.md:745–767`). These deltas include collection and output. No separate measured price for `snprintf`. Use **T** to reproduce. Avoid sampling `SYS CPU` mid-play.
- `web.c:38–40,366–408` blocks in accept or on a task notification. The initial socket timeout is 5 s. Verification sets 100 ms and allows 10 s without progress. Its 1,460 B reads need at least ~171 full-sized calls/s at the cap, more with short reads. Rate credit sleeps in ticks (`ota/ota_verify.c:200–231,294–308,341–362`). lwIP copies from pbufs to the web buffer (SDK `../third_party/lwip/lwip-stack/src/api/sockets.c:638,944–983`). The parser copies another ~250 KB/s into header, tag and aligned payload storage. Reading straight into the record would have to handle the shared first read, record boundaries, alignment, partial reads and rate accounting. Even 4 cycles/B saved on this copy alone would buy ~0.62 pp before additional socket calls. No evidence this is the dominant receive cost.
- The HIF itself does poll a DMA channel (SDK `drivers/net/wifi/wifi_platform/cc35xx/plat/hif.c:351–388,490–505`). The demo substitutes CPU copies for PSRAM staging in `wifi_xmem.c:10–41` via `firmware/cc35xx/makefile:508`. The historical 11% transport row includes the whole driver. There is no measured split for HIF polling vs PSRAM copy vs packet handling. V10's stock path raised transport to 15% and caused more drops and underruns (`docs/benchmark-experiments.md:335–363`). Keep the current path pending a stage profile.

## Board runs for Claude

These are proposed commands for a later board session. Run from the repo root in PowerShell on #2X with the signed 16 MB demo. Close the panel and other serial clients. Substitute the verified port for COM25 (`docs/led-poc.md:298–300`). Record the original fan duty, LED mode, scene and link. Use the fan commands only on a bench set up to stop and run the fan safely. Leave Wi-Fi in the same state for each pair. Network tests assume a joined board and the existing local test files named below.

Run a baseline, one change, then the baseline again. Repeat at least three times. Record medians and spread. Compare `100 − IDLE pct` and the specific task rows, plus tick idle. Normalize work using `runtime_us / frames`, `runtime_us / chunks` or `runtime_us / decimal MB`. For unequal link rates, multiply the saving in µs/MB by MB/s and divide by 10,000 for pp. Keep startup, first-use and post-use windows separate. The GUI number can be checked in a separate panel run.

### F · First isolate live drawing, then the paused floor

```powershell
$p = 'COM25'
python -B tools/console.py $p 0.15 "SYS LOG off" "BENCH INFO" "WIFI STATUS" "FAN STATUS" "LED STATUS" "LV STATS"
python -B tools/console.py $p 0.15 "LED AUTO" "LV RESUME" "LV PERF 0" "LV MEM 0" "LV MODE dtcm8s" "LV SCENE fan" "LV DEMO live" "FAN 0"
Start-Sleep -Seconds 12
python -B tools/console.py $p 0.15 "FAN STATUS" "LV STATS" "SYS RESET"
Start-Sleep -Seconds 20
python -B tools/console.py $p 0.15 "SYS CPU" "SYS STATS" "LV STATS" "FAN STATUS"
python -B tools/console.py $p 0.15 "FAN 60"
Start-Sleep -Seconds 12
python -B tools/console.py $p 0.15 "FAN STATUS" "LV STATS" "SYS RESET"
Start-Sleep -Seconds 20
python -B tools/console.py $p 0.15 "SYS CPU" "SYS STATS" "LV STATS" "FAN STATUS"
python -B tools/console.py $p 0.15 "LV PAUSE" "SYS RESET"
Start-Sleep -Seconds 20
python -B tools/console.py $p 0.15 "SYS CPU" "SYS STATS" "FAN STATUS"
python -B tools/console.py $p 0.15 "FAN 0" "LV RESUME"
```

Check `BENCH` for the version, `spi_hz=40000000`, `hsm=polling`, `prio=media-high`, `hif=cpu`, `video_xfer=host8` and `tasklog=1` (`firmware/cc35xx/app/main_app.c:190–214`). `LV STATS` reports and resets its own window (`lvport.c:257–283,369–370`). `SYS RESET` starts the CPU window. The short console drains and baud probe add some overhead. At zero tach expect few or no rendered frames. At 60% require stable nonzero RPM before using the result. Expect many small renders and higher `lvgl`. Holding the same duty while paused should remove most of that increase. If `lcd_console` stays high, check C9, incoming serial/HTTP jobs and actual image flags. If there is no tach, use B for the moving control.

### B · Deterministic rendering control

```powershell
python -B tools/console.py $p 10 "LV BENCH 1"
```

Allow for the tool's quiet waits before and after. Expect six rows, three modes each for sweep and realistic, with 256 ms warm-up per row. Compare dtcm8s across builds. One second is a smoke test. Realistic holds zero for much of the first second (`ui/ui_demo.c:53–69`). For timing, cover at least one 8 s triangle. To match F2b use `python -B tools/console.py $p 70 "LV BENCH 10"`. `task_busy_pct` subtracts measured DMA wait from elapsed frame work (`lvport.c:235–240`). Use the RTOS rows from F for task attribution.

### V · A/V, silent control and audio after stop

```powershell
$ip = Read-Host "Board IPv4 from WIFI STATUS"
python -B tools/console.py $p 0.15 "SYS LOG off" "LV PAUSE" "ASSET LIST"
```

If needed, the next upload **replaces the retained PSRAM pack**. Skip it if the correct pack is loaded. Confirm `src=psram`, `v_real` at 150 frames and 30 fps, and `v_real_audio` at `44100x2` with `format=4` (`assets/asset_audio.h:6`).

```powershell
python -B tools/packpush.py $ip build/demo-real-av.bin
python -B tools/console.py $p 0.15 "ASSET SRC psram" "ASSET LIST" "LED AUTO" "SYS RESET"
Start-Sleep -Seconds 20
python -B tools/console.py $p 0.15 "SYS CPU"
```

For long plays use `python -B` from the repo root and paste the following in the Python console. `tools/benchrun.py:134–196` waits for the terminal reply. This avoids counting a long silence timeout as idle after the clip. No other serial client can own the port during this block.

```python
import sys, serial
sys.path.insert(0, 'tools')
from benchrun import Board
port = serial.Serial('COM25', 4000000, timeout=0.04, write_timeout=5)
b = Board(port)
b.command('LV PAUSE', 'LV OK')

def play(cmd):
    b.command('SYS RESET', 'SYS RESET OK')
    result = b.command(cmd, 'ASSET OK', 60)[1]
    cpu = b.command('SYS CPU', 'SYS CPU window_ms=')[1]
    print(*result, *cpu, sep='\n')

play('ASSET PLAY v_real 2')
play('ASSET PLAY v_real 2 noaudio')
b.command('LED OFF', 'LED OK')
b.command('LED STATUS', 'LED running=')
play('ASSET PLAY v_real 2')
b.command('LED STATUS', 'LED running=')
b.command('LED AUTO', 'LED OK')
port.close()
exit()
```

Expect `ASSET AV` then `ASSET PLAY` then `ASSET AV`, 300 frames per run in ~10 s, no errors, drops or underruns. Check stopped-worker cost immediately afterwards with LVGL still paused.

```powershell
python -B tools/console.py $p 0.15 "AUDIO STATUS" "LED STATUS" "SYS RESET"
Start-Sleep -Seconds 20
python -B tools/console.py $p 0.15 "SYS CPU" "SYS STATS"
```

### U · Verify alone, then V+U

```powershell
python -B tools/siv_push.py build/mb16/update-0.4.0.0.siv --verify --rate 250 --dry-run
python -B tools/console.py $p 0.15 "LV PAUSE" "LED AUTO" "SYS RESET"
python -B tools/siv_push.py $ip build/mb16/update-0.4.0.0.siv --verify --rate 250
python -B tools/console.py $p 0.15 "SYS CPU" "SYS STATS" "LED STATUS"
```

Use the same known-good demo-key container throughout. Expect `ok=true`, `staged=false`, the expected chunk count and about 250 KB/s alone. `ms_crypto` includes preemption and `ms_recv` includes pacing. The result fields are in `ota/ota_verify.c:157–183,341–363`. Repeat the **first** A/V play in V with LED AUTO. Start the following command in a second PowerShell terminal about 0.5 s into that play, with the same IP.

```powershell
$ip = Read-Host "Board IPv4 from WIFI STATUS"
python -B tools/siv_push.py $ip build/mb16/update-0.4.0.0.siv --verify --rate 250
```

Enter the IP before launching playback. Check that the whole verify fits the CPU window and include its actual throughput. The ~70% busy comparison is a whole-play average. A shorter window while verification is active can be busier (81% at 232 KB/s in `docs/demo-qa.md:67–73`). `docs/led-poc.md:37–48` measured ~30% idle, `lcd_console` ~27.1% and ~9.1 ms average decode in this 10 s comparison. Require clean sound, 300 frames, no late/drop/underrun events and LED errors zero. Compare the same window with V alone.

After timing, check both negative fixtures from `scripts/build-16mb-demo.ps1:37–45` and retry. Expect `reason=tag` after zero and one successful chunk respectively, then success. The first two commands intentionally return a failure status.

```powershell
python -B tools/siv_push.py $ip build/mb16/update-0.4.0.0-tampered.siv --verify --rate 250
python -B tools/siv_push.py $ip build/mb16/update-0.4.0.0-tampered-late.siv --verify --rate 250
python -B tools/siv_push.py $ip build/mb16/update-0.4.0.0.siv --verify --rate 250
```

### W and T · Wi-Fi snapshots and panel overhead

For W measure a quiet minute, then repeat with 30 console status requests. The console tool sends a baud probe each invocation. Keep that overhead identical across builds and use the Wi-Fi worker delta for C13. Use the quiet row for C9.

```powershell
python -B tools/console.py $p 0.15 "LV PAUSE" "SYS LOG off" "SYS RESET"
Start-Sleep -Seconds 60
python -B tools/console.py $p 0.15 "SYS CPU"
python -B tools/console.py $p 0.15 "SYS RESET"
1..30 | ForEach-Object {
    python -B tools/console.py $p 0.15 "WIFI STATUS"
    Start-Sleep -Milliseconds 1500
}
python -B tools/console.py $p 0.15 "SYS CPU" "LV RESUME"
```

Use the returned `window_ms` for the actual rate. For T keep the A/V pack loaded and run the existing telemetry comparison. Compare busy, `susp_us` and video p99 for the panel, recording and scan modes.

```powershell
python -B tools/telemetry_cost.py --port $p --clip v_real --loops 6 --runs 3
```

### P · Pack upload without play

Only run with a replaceable PSRAM pack. The first upload reproduces the UPL1 input. Use the demo pack alone if the ring test file is unavailable and compare like with like. The last upload restores the demo clip.

```powershell
python -B tools/console.py $p 0.15 "SYS LOG off" "LV RESUME" "LED AUTO" "SYS RESET"
python -B tools/packpush.py $ip build/ring-test.bin
python -B tools/console.py $p 0.15 "SYS CPU" "LED STATUS" "ASSET LIST"
python -B tools/packpush.py $ip build/demo-real-av.bin
```

Expect a valid PSRAM pack, zero LED errors and a short finish. `tools/packpush.py:182–192` also does one status GET. Keep it in both windows. To check C9's bulk path separately with the same replaceable pack use `python -B tools/packload.py $p build/demo-real-av.bin --dest psram` and compare retries and final validation.

### I · Optional install experiment, separate from verification

**This writes flash and stages a trial.** Only for an explicitly authorized disposable board test with a matching newer signed SIV, known recovery procedure and inactive slot already READY. Keep the 0.4.0.0 verify fixture out of this test. Inspect status before proceeding. Match starting slot state across firmware versions.

```powershell
python -B tools/siv_push.py $ip --status
$candidate = Read-Host "Path to approved newer 16 MB signed demo SIV"
python -B tools/siv_push.py $candidate --install --rate 250 --dry-run
python -B tools/console.py $p 0.15 "LV PAUSE" "SYS RESET"
python -B tools/siv_push.py $ip $candidate --install --rate 250
python -B tools/console.py $p 0.15 "SYS CPU" "SYS STATS"
python -B tools/siv_push.py $ip --status
```

Expect `staged=true` and reboot pending. Exclude runs with sector erase from C6. The earlier pre-erased runs had `ms_start=0` (`docs/benchmark-experiments.md:775–810`). No reboot or acceptance is part of these measurements. Restore original bench settings after the non-install tests.

## Checked, not wasteful

- **Partial rendering and SPI.** `lvport.c:99–125,159–172` uses two partial bands from `lcd_buffers.c:8–12,23–27`. The default dtcm8s draws swapped RGB565 directly. The optional dtcm8c pays a separate swap. `st7789.c:348,443–454,526–567,757–789` blocks on a semaphore for pixel DMA. Short FIFO/status polls remain for command and drain synchronization. A fresh window needs 11 command bytes, contiguous bands can continue. A full frame takes `115200 × 8 / 40 MHz = 23.04 ms` on the wire. Other tasks can run during that transfer.
- **Video data movement.** `firmware/cc35xx/makefile:252–273`, `asset_player.c:78–95,521–534`, `assets/asset_playback.c:53–93` and `av_player.c:171–232` decode or copy RAW directly from the selected pack to alternate wire-order DTCM bands. SKIP avoids transfer, with prior-band recovery on jumps (`assets/asset_av.c:25–45`). No routine swap or intermediate full frame. Seven 16,320 B bands and one 960 B tail fit the 16,383 B job limit. Keep 8-bit DTCM SPI. Host DMA cannot read flash/PSRAM, 16-bit DTCM DMA corrupts pixels, and DMEM runs at half the DTCM clock.
- **LZ4 and sync.** `assets/asset_lz4.c:28–89,101–149` handles offsets 0/1 by fill, 2/4 by word repeats, ≥8 by 8-byte copies and other overlaps bytewise. No measured frequency for more special cases. The real-clip board sweep found 8,117 µs at `-Oz` vs 8,001 at `-O2` and 21,047 stock. Prefetch cost more (`docs/benchmark-experiments.md:488–525,599–611`). The ring run's ~9.1 ms × 30 is ~27.3 pp of elapsed decode, including preemption. Audio-based pacing blocks when early and preserves rational sample deadlines.
- **Larger SIV records and flash erase.** `common/ota/siv_ota.c:64–66` and `tools/siv_push.py:116–117` enforce 4 KiB on the board and dry run. Doubling three 4 KiB buffers adds 12,288 B. The earlier ring link's 27,947 B free would fall to 15,659 B, below the 16,384 B DMEM floor (`docs/led-poc.md:261–269`, `docs/memory-map.md:58`). That needs a protocol and storage redesign. The sector erase critical section remains outside this audit (`docs/chip-limits.md` #8). Pre-erase moves the interruption in time.

## Board results, 2026-12-20 (0.6.0.7, baseline)

Board #2X (serial `LS420DOM`, COM47), firmware 0.6.0.7 (build 1630064), not reflashed. Joined `SpiTest` Wi-Fi (192.168.143.5, RSSI -64 to -68). Demo pack `build/demo-real-av.bin` uploaded before the play runs. Update file `build/mb16/update-0.4.0.0.siv`, verify only. Each run is `tools/cpu_bench.py`, three times; "busy" is 100 - IDLE. Raw output is in `build/cpu1-board/` (git-ignored). The demo panel was closed. All plays: 300 frames, late=0, dropped=0, underruns=0, i2s_errors=0 (E, no audio: achieved_fps=30.000, late=0, errors=0).

| Run | Busy % (3 runs) | lvgl | lcd_console | audio | http | led | Notes |
|---|---|---|---|---|---|---|---|
| A idle, fan stopped | 3.5 / 3.5 / 3.5 | 1.80 | 0.93 | - | - | 0.46 | 0 fps (static screen) |
| B idle, fan 60 | 37.4 / 37.4 / 37.4 | 34.26 | 1.98 | - | - | 0.70 | 58.8 fps, 3141-3145 RPM |
| B' idle, fan 100 (1 run) | 37.3 | 34.22 | 1.98 | - | - | 0.69 | 58.8 fps, 4914 RPM |
| C B with LVGL paused | 1.8 / 1.8 / 1.8 | 0.16 | 0.86 | - | - | 0.42 | 0 fps, 3114-3129 RPM |
| D A/V play | 33.6 / 33.5 / 33.7 | 0.19 | 25.50 | 5.71 | - | 0.49 | audio_decode 1519 us/frame, min_ring 3, video_decode 8.6 ms avg |
| E no-audio play | 32.8 / 32.6 / 33.1 | 0.18 | 29.63 | 0.86 | - | 0.46 | 30.000 fps, decode 8.2 ms avg |
| F A/V, LEDs off | 32.8 / 32.9 / 33.0 | 0.18 | 25.36 | 5.67 | - | 0.00 | |
| G idle after play (LVGL paused) | 3.2 / 3.3 / 3.3 | 0.16 | 0.87 | 0.78 | - | 0.39 | audio task still wakes after stop |
| H A/V + verify | 73.8 / 71.7 / 73.2 | 0.23 | 27.28 | 6.06 | 20.59 | 0.56 | verify ok, tcpip 5.0, transport 12.8 |
| I pack upload | 78.6 / 76.3 (I1: 37.5, outlier) | 0.57 | 2.13 | 1.15 | 24.4 (I2, I3) | 0.55 | I1 took 20.0 s instead of 8.6 s (slow Wi-Fi), kept in raw |

Extra runs: verify alone with the board idle (LVGL paused, `siv_push --verify --rate 250`): 434 chunks, 238 KB/s, ms_total 7447, ms_crypto 2230 (30% of the time), http 23.3% over 8.6 s, `runtime_us / chunks` = 4.62 ms. Direct pack uploads (`packpush`): 553-662 KB/s, `crc_ms` 1638 / 1724 / 1801, `finish_ms` 15.6-20.5.

Findings:

- **C1: build.** lvgl is 34.26 in B and 1.80 in A, so the spinning fan costs 32.5 points (the audit estimated 10-16). C is 0.16, so the cost is drawing, not fan control. B' at fan 100 is the same (34.22), so it does not scale with speed; it follows the 58.8 fps redraw.
- **C2: build (reviewer, overriding the agent's unclear).** Both CRC recurrences run per chunk while the data arrives (the whole-pack CRC and the entry CRCs over the same bytes), not as a pass at the end, so a short `finish_ms` does not show the second recurrence is gone. The 0.6.0.9 control run below has `asset_pack_crc_feed` and its `crc_ms` did not move. Agent's note: CRC is large: `crc_ms` is 1.6-1.8 s of an 8-9 s upload (18-24% of the time). But `finish_ms` is only 15-20 ms, so the board does not appear to run a second whole-pack pass at the end. Confirm what build 1630064 contains (the source already has `asset_pack_crc_feed`) before building.
- **C3: build.** ms_crypto is 30% of verify time (2230 of 7447 ms). That is the largest part of the http row (20.6 points in H).
- **C4: build.** E's `lcd_console` is 29.63 against D's 25.50, 4.1 points higher with no audio to pace it, inside the audit's 3-5.
- **C5: build.** audio is 5.71 in D (threshold 3; audit estimate 5.8), about 4.6% of a 33.3 ms frame at 1519 us.
- **C6: not measured** (needs an install, which this session does not do).
- **C7, C8: unclear.** At most 1.3 points each by the audit, and not separable from the 4.62 ms per-chunk figure without the fixes.
- **C9: build.** A's `lcd_console` is 0.93, above the 0.5 threshold.
- **C10: build.** G's audio row is 0.78 where A has none, just above the audit's 0.2-0.7.
- **C11: unclear.** F is 0.14 points lower on `lcd_console` (25.36 against 25.50), at the edge of the run-to-run spread of about 0.1.
- **C12, C13: not measured.**

H minus D is 39.4 points of busy: http 20.6, transport 12.8 and tcpip 5.0 (Wi-Fi receive path), `lcd_console` +1.8. So http holds about half of the update cost, not most of it. The rest is the Wi-Fi receive path, which none of C1-C13 targets.

Fixes to build, ranked by measured points saved:

1. C1 (idle fan screen): about 32 points, idle only. Video and update runs show lvgl at 0.2, so it does not help the demo clip or H.
2. C3 (H, up to the audit's 4-9 of the 20.6 http points).
3. C5 (D and H): about 2.5-4 of the 5.7 audio points.
4. C4 (silent video): about 4 points.
5. C2, once the build contents are confirmed: up to 18-24 points during an upload.
6. C9 (about 0.5), C10 (about 0.5), then C7, C8 and C11 (each at most about 1).

### Same scenarios on the merged build (zip + local changes), 2026-12-20

Reviewer's note: this is a control run, not CPU2. The demo PC's `zip-import` tree is `origin/master` plus older demo-PC code, with no CPU2 group, and it was built with the wrong compiler. Its numbers match 0.6.0.7 within 0.5 points, which shows the run-to-run spread. The image was never committed: roll it back on the board, don't accept it.

Same board, runs and thresholds as above. Firmware `0.6.0.9`, built from the merged working tree (uncommitted, so the board's `build=` shows the git SHA `5c94e8f`) with TI Clang 4.0.2 instead of the pinned 4.0.4. It was installed as a signed update over Wi-Fi from 0.6.0.7 and is in **trial**, not accepted. Raw output: `build/cpu1-board-merged/`. All plays 300 frames, late=0, dropped=0, underruns=0, i2s_errors=0 (E: 29.999-30.000 fps, late=0).

| Run | Busy % (3 runs) | lvgl | lcd_console | audio | http | led | Notes |
|---|---|---|---|---|---|---|---|
| A idle, fan stopped | 4.5 / 4.5 (A1 5.4) | 1.90 | 0.96 | - | - | 0.48 | Wi-Fi up: tcpip 0.18, cme 0.23, transport 0.39. A1 ran last, after plays, so the audio task shows 0.79 |
| B idle, fan 60 | 39.0 / 39.0 / 38.8 | 34.58 | 2.03 | - | - | 0.70 | 58.8 fps, 3100-3112 RPM |
| B' idle, fan 100 (1 run) | 38.8 | 34.55 | 2.02 | - | - | 0.69 | 4865 RPM |
| C B with LVGL paused | 2.5 / 2.5 / 2.5 | 0.16 | 0.88 | - | - | 0.44 | |
| D A/V play | 33.4 / 33.4 / 33.7 | 0.18 | 25.45 | 5.69 | - | 0.49 | |
| E no-audio play | 32.7 / 32.7 / 32.6 | 0.18 | 29.47 | 0.87 | - | 0.46 | |
| F A/V, LEDs off | 33.1 / 33.0 / 32.8 | 0.17 | 25.43 | 5.70 | - | 0.00 | |
| G idle after play | 3.3 / 3.3 / 3.3 | 0.16 | 0.88 | 0.78 | - | 0.39 | |
| H A/V + verify | 71.7 / 71.6 (H1 52.8: slow Wi-Fi, 13.1 s) | 0.24 | 27.42 | 6.09 | 20.5 | 0.55 | transport 11.4, tcpip 4.5 |
| I pack upload | 83.4 / 81.8 (I1 68.5: 9.4 s) | 0.69 | 2.42 | 1.24 | 27.7 | 0.56 | transport 35.7, tcpip 14.1, IDLE 16.6; 7.6 s per upload |

Direct uploads (`packpush`): 658 and 701 KB/s, `crc_ms` 1663 and 1597, `finish_ms` 11.6 and 14.6.

Against 0.6.0.7 (same table above):

- **Play (D, E, F), idle fan screen (B, B'), G:** within 0.1 to 0.5 points of 0.6.0.7 on every task. The merge did not change these numbers. C1, C4, C5, C9, C10 and C11 verdicts stand.
- **Idle, no fan (A, C):** about 1 point higher (4.5 against 3.5, and 2.5 against 1.8). That is the Wi-Fi tasks (tcpip, cme, transport, about 0.8 together): the 0.6.0.7 idle runs had Wi-Fi down, these had it joined. It is a test condition, not a code change. To compare cleanly, rerun A and C on 0.6.0.7 with Wi-Fi joined.
- **H (A/V + verify):** `http` 20.5 against 20.6, busy 71.7 against 71.7 to 73.8. No change; C3 stands. `transport` is 11.4 against 12.8 and `tcpip` 4.5 against 5.0.
- **I (upload):** `http` is 27.7 against 24.4 and busy about 82 against 77, but the upload also ran faster (7.6 s against 8.6 s), so the same work lands in a shorter window. `crc_ms` is 1597 to 1663 against 1638 to 1801 and `finish_ms` 11.6 to 14.6 against 15.6 to 20.5. C2 stays unclear: the zip's streamed CRC (`asset_pack_crc_feed`) did not lower `crc_ms` in this measurement. I did not confirm what `crc_ms` counts.

## CPU2 implementation

**G1 (C1).** The fan captures 40×40 pixels from LVGL's rendered bands before drawing the blades. Only a complete tile can cover the arc. Duty, resolved styles, scene and pixel format invalidate it. The live UI test counted zero arc draws across 119 phase changes per format. Before and after, run `build/host/Debug/spi_sim.exe --dump <ms> <bmp> --scene fan --demo off --format <fmt> --input <steps> --print-state` for 0, 96, 208 and 384 ms, `rgb565` and `rgb565s`, and `+25`, `+50`, `+80`, `+80,click`. All 32 BMP pairs under `build/cpu2/{before,after}` matched byte for byte, including the focus change.

**G2 (C4, C11).** Silent play sleeps in ticks against each absolute deadline, checking Wi-Fi stop and upload at least every 10 ms of requested sleep. Fixed LED modes skip edge sums and publication for the play. AUTO keeps sampling through OTA overlays. Host LED tests cover mode selection, pending requests, overlays and a disabled publisher. Check long-run timing and preemption in E and compare D with F.

**G3 (C5).** Aligned little-endian PCM16 stereo fills copy interleaved spans up to the block boundary. The scalar path still handles odd addresses, short final fills, mono and IMA. Host tests compared 256-pair reads and cursors against an unaligned scalar reference across blocks and loops at 22.05 and 44.1 kHz.

**G4 (C10).** The I2S task parks on a counted notification only when fully stopped. Requests, playback, drain and recovery retain timed checks. Fake I2S tests check the selected waits at request, start, natural end, stop, drain timeout, retry and exhausted recovery. Compare G with the pre-play idle floor in A.

**G5 (C3, C7, C8).** Cache S2V through the immutable header for one transfer, submit the aligned prefix in one CMAC update and authenticate directly in the HSM's existing DMEM output before synchronous FWU use. RFC 5297, Python interoperability and SIV2 tests cover split feeds, a 17-byte tail, update counts, early and late tamper, forced crypto failure, wipe and retry. H still needs a real HSM with I2S active.

**G6 (C2).** Combine the header/table CRC and locally computed entry CRCs in order, using the stored lengths after checking contiguous coverage. Invalid layouts and retained-pack rechecks use the full validator. Tests compare every split of a small pack against direct CRCs, exercise random chunks and 256 entries, and check rejection of damaged data, tables, whole CRCs and malformed offsets.

**G7 (C9).** Four empty console reads allow a ten-tick service-queue wait. Activity resumes immediate draining. At 4 Mbaud 8N1, ten ticks admit 4,000 of 8,192 bytes. After READY, the separate reader waits at most two ticks per miss (800 bytes) and the sender waits for an ACK after at most 4,108 bytes. The host loader retry test passed. Confirm zero NAKs on the real UART and compare idle polling in A and HTTP finish time in I.

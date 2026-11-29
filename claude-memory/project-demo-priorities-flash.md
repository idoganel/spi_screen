---
name: project-demo-priorities-flash
description: "Owner rules for the dryer-fan demo - video/UI smoothness beats OTA speed; CC35xx max 8 MB code, 16 MB flash = 8 code + 8 data; image never ~11 MB"
metadata:
  node_type: memory
  type: project
  originSessionId: 021cb8e9-b58e-4f89-ab8d-fe3fff0ecb79
  modified: 2026-11-27T16:13:42.891Z
---

Owner statements, 2026-11-27:
- The demo client's top priority is smooth video and UI. OTA speed is secondary, so a slower OTA that never disturbs media wins.
- The CC35xx can execute at most 8 MB of code from flash. On the 16 MB part the other 8 MB is data only. The demo image will never be ~11 MB, so 16 MB is plenty. The architecture plan's 11 MB extrapolation is arithmetic only.
- The goal is to benchmark the chip. Experiments go head-to-head, one change per build, logged in `docs/benchmark-experiments.md`.

**Why:** the owner corrected my claim that the 11 MB image needs 32 MB flash.
**How to apply:** don't propose bigger flash for OTA. Weigh OTA changes by their effect on video/UI/audio first. Split changes so each one's effect is measurable. Related: [[project-dryer-fan-lvgl]], [[project-siv-ota]].

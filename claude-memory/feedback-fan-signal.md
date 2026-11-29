---
name: feedback-fan-signal
description: "Before a visual check on board #2X, set the fan to 100% as a \"look now\" signal, then back to 0% after"
metadata:
  node_type: memory
  type: feedback
  originSessionId: 021cb8e9-b58e-4f89-ab8d-fe3fff0ecb79
  modified: 2026-11-27T23:04:12.950Z
---

When the owner needs to watch the screen (video plays, pixel tests), signal with the fan: `FAN 100` about 3 s before the thing to watch starts, and `FAN 0` when it's done. Also pause LVGL (`LV PAUSE`) and loop the clip (`ASSET PLAY <id> 3`) so there's enough to see.

**Why:** owner, 2026-11-28. Plays during long sweeps last 5 s out of ~5 min, and they kept seeing only a still frame and couldn't tell when to look.
**How to apply:** any board step whose result is visual. The logs can't see the panel: the h16 transfer mode reported 600 good frames while the screen was frozen. So never accept a display change from logs alone. Related: [[project-dryer-fan-lvgl]].

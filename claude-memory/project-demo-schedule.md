---
name: project-demo-schedule
description: "Demo plan from 2026-11-28 - team leader 11-29, wider audience 12-01; 16 MB W25Q12PW main flash fitted 11-29; PC panel is audience-facing; state of the demo stack at end of 11-28"
metadata:
  node_type: memory
  type: project
  originSessionId: 021cb8e9-b58e-4f89-ab8d-fe3fff0ecb79
  modified: 2026-11-29T00:04:14.426Z
---

Owner, 2026-11-28:
- **2026-11-29:** demo to the team leader. That morning the owner swaps the LaunchPad main flash for the 16 MB W25Q12PW. They have a spare 4 MB LaunchPad as a fallback, and the team leader suggested the swap, so don't argue about timing risk.
- **2026-12-01:** demo to more people.
- The PC panel (`tools/demo_gui.py`, PySide6) is shown to the audience: presentation-grade, no dev aids. The fan "look now" signal ([[feedback-fan-signal]]) is for our own board checks only.
- Highlight order: video + audio + update first, then video + update. The fan screen is a bonus.
- LVGL demos may be trimmed or modified; the goal is the *feeling*, not the score.
- The music demo should get real sound. The owner will provide an audio file; the clip's own track has only "one knock".
- The tach "2× RPM under load" was the owner's logic-analyzer probe injecting noise, not firmware. No tach filter was added; the code is parked in the scratchpad.

State at the end of 2026-11-28 (master after UB1):
- **Demo image:** `CC35_DEMO=1` (4 MB) includes the 4 LVGL demos, `ASSET PLAY ... noaudio`, and `POST /asset/stop` (demo build only; the default product has no room).
- **16 MB:** `CC35_DEMO=1 CC35_FLASH_MB=16` installs over Wi-Fi (O1c, offline only). Handoff in `docs/tasks/O1c-board-handoff.md`.
- **Console UART:** 4 Mbaud by default (UB1, owner: "very reliable"). Tools use `tools/serial_config.py` and fall back to 115200 once.
- **Board check on 2026-11-28:** A/V highlight 900 frames, over50=0, gap SD 0.65 ms, with an OTA verify at about 223 KB/s. Music demo 28.6 fps.

State at 08:45 on 2026-11-29 (master `66bf57d`, FE1c merged, nothing pushed):
- The owner disconnected board #2X to fit the 16 MB W25Q12PW; back about an hour later. Its last image was the 4 MB FE1b stress build.
- The erase-audio experiment (FE1/FE1b/FE1c, owner's idea: keep I2S live in RAM through sector erases) is waiting for an A/B/A run on the Winbond. Plan and commands: `docs/handoff-2026-11-29.md` section 2.

**Why:** sets what each piece of work is for and which deadline it serves.
**How to apply:** prioritize work that's visible in the demo. Related: [[project-demo-priorities-flash]], [[project-dryer-fan-lvgl]], [[project-flash-chip-eval]].

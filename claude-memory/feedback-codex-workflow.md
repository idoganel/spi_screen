---
name: feedback-codex-workflow
description: "In spi_screen, delegate implementation to Codex (codex-delegate skill), parallel worktrees allowed, commits allowed, board #2X may be flashed"
metadata:
  node_type: memory
  type: feedback
  originSessionId: 617a4c88-d401-4e42-9938-3f18ac59b873
  modified: 2026-11-28T20:01:06.597Z
---

For spi_screen the user wants code written by Codex via the codex-delegate skill (launcher at /c/Users/ido42/.claude/skills/codex-delegate/scripts/run_codex.sh in Git Bash; `~/global_skills` does not resolve there), with Claude writing specs, reviewing, verifying and committing. Several Codex runs in parallel git worktrees are fine for independent tasks. Committing on master (task-ID prefix) is allowed. Claude may flash board #2X (XDS110 LS4205DO, console COM17 115200) and read the console itself.

**Why:** the user wants to save Claude usage/context; they said so explicitly (2026-11-17).
**How to apply:** write docs/tasks/<ID>.md, launch in background, review diff + rerun scripts/check.ps1 and scripts/build-fw.ps1, run board tests over COM17 with a pyserial helper (run python without -I so the user site-packages pyserial loads). When Codex hits its usage limit mid-task, the user wants a Claude Sonnet subagent sent to finish the work in the same worktree (spec + AGENTS rules + what's left), not a wait for the Codex reset (2026-11-18). But new tasks should wait for Codex to be available again rather than go to Sonnet, unless the user says otherwise (2026-11-18: "after it finishes, wait with the next step for codex"). A one-off "use a sonnet subagent for X" covers only X: on 2026-11-28 I kept sending new tasks (visual pass, AV2, O1c, PS1, GUI2) to Sonnet afterwards and the owner had to say "use the codex skill to preserve your usage". Sonnet visual passes on the PC panel are the one useful exception (Codex's sandbox can't import PySide6), but ask first. Bitdefender on this PC kills/quarantines executables that are copied or renamed and then run (Codex did `Copy-Item spi_sim.exe before.exe` in F3), and dislikes bursts of inline PowerShell; specs/AGENTS.md must forbid both. Don't run verification the user already did (they confirmed 8-bit DTCM DMA themselves). Related: [[project-dryer-fan-lvgl]].
